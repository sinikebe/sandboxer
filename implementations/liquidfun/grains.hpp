#pragma once
#include "../multiphase/points.hpp"
#include <Box2D/Box2D.h>
#include <deque>

namespace liquid {
struct Grain {
    b2Body *body;
    int64_t pixels;
    double mass, energy, inertia;

    double temperature(double gravity, int height) const {
        const double kinetic = .5 * (mass * body->GetLinearVelocity().LengthSquared() +
                                     inertia * body->GetAngularVelocity() * body->GetAngularVelocity());
        return (energy - kinetic) / mass - gravity * (height - body->GetWorldCenter().y);
    }
};

// Each convex body carries the area, mass and total energy of its source pixels.
class Grains : public b2ContactListener {
    const multi::Domain &domain;
    b2World &simulation;
    std::deque<Grain> grains; // Body user data stays valid when the brush adds grains.
    uint32_t orientation;
    b2PolygonShape prototype;
    float prototypeArea;
    mutable std::vector<std::vector<const Grain *>> bins;

    void PostSolve(b2Contact *contact, const b2ContactImpulse *impulses) override {
        auto *a = static_cast<Grain *>(contact->GetFixtureA()->GetBody()->GetUserData());
        auto *b = static_cast<Grain *>(contact->GetFixtureB()->GetBody()->GetUserData());
        if (!a || !b)
            return; // A stationary wall does no work.
        b2WorldManifold m;
        contact->GetWorldManifold(&m);
        const b2Vec2 tangent = b2Cross(m.normal, 1.f);
        for (int i = 0; i < impulses->count; ++i) {
            const b2Vec2 impulse =
                impulses->normalImpulses[i] * m.normal + impulses->tangentImpulses[i] * tangent;
            const b2Vec2 va = a->body->GetLinearVelocityFromWorldPoint(m.points[i]);
            const b2Vec2 vb = b->body->GetLinearVelocityFromWorldPoint(m.points[i]);
            const double work = .5 * b2Dot(impulse, va + vb);
            a->energy -= work;
            b->energy += work;
        }
    }

  public:
    static constexpr double density = 2.65;
    static constexpr float friction = .82f;

    Grains(const multi::Domain &d, b2World &world, uint32_t seed)
        : domain(d), simulation(world), orientation(seed), bins(d.nx * d.ny) {
        const b2Vec2 vertices[] = {{-.55f, -.25f}, {-.32f, -.48f}, {.42f, -.40f},
                                   {.55f, .25f},   {.32f, .48f},   {-.42f, .40f}};
        prototype.Set(vertices, 6);
        b2MassData data;
        prototype.ComputeMass(&data, 1.f);
        prototypeArea = data.mass;
        simulation.SetContactListener(this);
    }
    ~Grains() override { simulation.SetContactListener(nullptr); }
    void add(const multi::Point &p) {
        b2BodyDef def;
        def.type = b2_dynamicBody;
        def.position.Set(float(p.pos.x), float(p.pos.y));
        orientation = 1664525u * orientation + 1013904223u;
        def.angle = float(orientation >> 8) * (b2_pi / 16777216.f);
        b2Body *body = simulation.CreateBody(&def);
        // Scale a valid hull. Building a new hull from tiny brush grains would
        // let Box2D's vertex-welding tolerance collapse them into a unit box.
        b2PolygonShape shape = prototype;
        const float scale = float(std::sqrt(p.pixels / (domain.area * prototypeArea)));
        for (int i = 0; i < shape.m_count; ++i)
            shape.m_vertices[i] *= scale;
        shape.m_centroid *= scale;
        shape.m_radius = std::min(shape.m_radius, .05f * scale);
        b2FixtureDef fixture;
        fixture.shape = &shape;
        fixture.density = float(p.mass * domain.area / p.pixels);
        fixture.friction = friction;
        body->CreateFixture(&fixture);
        const double inertia = body->GetInertia() - body->GetMass() * body->GetLocalCenter().LengthSquared();
        grains.push_back({body, p.pixels, p.mass, p.energy, inertia});
        body->SetUserData(&grains.back());
    }
    void reindex() const {
        for (auto &bin : bins)
            bin.clear();
        for (const auto &g : grains) {
            b2AABB bounds;
            g.body->GetFixtureList()->GetShape()->ComputeAABB(&bounds, g.body->GetTransform(), 0);
            const int x0 = std::max(0, int(std::floor(bounds.lowerBound.x)));
            const int y0 = std::max(0, int(std::floor(bounds.lowerBound.y)));
            const int x1 = std::min(domain.nx - 1, int(std::floor(bounds.upperBound.x)));
            const int y1 = std::min(domain.ny - 1, int(std::floor(bounds.upperBound.y)));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    bins[y * domain.nx + x].push_back(&g);
        }
    }
    const Grain *at(multi::Vec pos) const {
        const b2Vec2 point{float(pos.x), float(pos.y)};
        for (const Grain *grain : bins[domain.index(pos)])
            if (grain->body->GetFixtureList()->TestPoint(point))
                return grain;
        return nullptr;
    }
    size_t size() const { return grains.size(); }
    void tally(multi::Budget &b) const {
        for (const auto &g : grains) {
            b.sand += g.pixels * multi::quantum;
            b.energy += g.energy;
        }
    }
};
} // namespace liquid
