#pragma once
#include "../multiphase/points.hpp"
#include <Box2D/Box2D.h>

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
    std::vector<Grain> grains; // Storage stays fixed: Box2D holds pointers to these entries.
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

    void create(const multi::Point &p, const b2PolygonShape &shape, float angle) {
        // Allocate the stable user-data entry before handing a body to Box2D.
        grains.push_back({nullptr, p.pixels, p.mass, p.energy, 0});
        b2BodyDef def;
        def.type = b2_dynamicBody;
        def.position.Set(float(p.pos.x), float(p.pos.y));
        def.angle = angle;
        b2Body *body = simulation.CreateBody(&def);
        b2FixtureDef fixture;
        fixture.shape = &shape;
        b2MassData data;
        shape.ComputeMass(&data, 1.f);
        fixture.density = float(p.mass / data.mass);
        fixture.friction = friction;
        body->CreateFixture(&fixture);
        auto &grain = grains.back();
        grain.body = body;
        grain.inertia = body->GetInertia() - body->GetMass() * body->GetLocalCenter().LengthSquared();
        body->SetUserData(&grain);
    }

  public:
    static constexpr double density = 2.65;
    static constexpr float friction = .82f;

    Grains(const multi::Domain &d, b2World &world, uint32_t seed)
        : domain(d), simulation(world), orientation(seed), bins(d.nx * d.ny) {
        grains.reserve(limit());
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
        // Scale a valid hull. Building a new hull from tiny brush grains would
        // let Box2D's vertex-welding tolerance collapse them into a unit box.
        b2PolygonShape shape = prototype;
        const float scale = float(std::sqrt(p.pixels / (domain.area * prototypeArea)));
        for (int i = 0; i < shape.m_count; ++i)
            shape.m_vertices[i] *= scale;
        shape.m_centroid *= scale;
        shape.m_radius = std::min(shape.m_radius, .05f * scale);
        orientation = 1664525u * orientation + 1013904223u;
        create(p, shape, float(orientation >> 8) * (b2_pi / 16777216.f));
    }
    void load(const SbxScene &scene, double gravity) {
        // Fit each grain inside the source pixels of its own cell. A flat bed
        // tiles edge to edge, including the partially filled row at its surface.
        struct Bounds {
            int x0, y0, x1, y1;
        };
        std::vector<Bounds> bounds(domain.initial.size(), {domain.width, domain.height, 0, 0});
        for (int y = 0; y < domain.height; ++y)
            for (int x = 0; x < domain.width; ++x) {
                if (scene.materiaux[size_t(y) * domain.width + x] != SBX_SABLE)
                    continue;
                auto &b = bounds[domain.index(domain.position(x, y))];
                b.x0 = std::min(b.x0, x);
                b.y0 = std::min(b.y0, y);
                b.x1 = std::max(b.x1, x + 1);
                b.y1 = std::max(b.y1, y + 1);
            }
        for (size_t i = 0; i < bounds.size(); ++i) {
            const auto &c = domain.initial[i];
            const int n = c.count[SBX_SABLE];
            if (!n)
                continue;
            const auto &b = bounds[i];
            const double scale = std::sqrt(double(n) / ((b.x1 - b.x0) * (b.y1 - b.y0)));
            const double hx = .5 * scale * (b.x1 - b.x0) / domain.dx;
            const double hy = .5 * scale * (b.y1 - b.y0) / domain.dy;
            auto pos = c.centre[SBX_SABLE] / n;
            // Limit the shift about the true centroid to the unoccupied width.
            const double cx = .5 * (b.x0 + b.x1) / domain.dx, cy = .5 * (b.y0 + b.y1) / domain.dy;
            const double mx = .5 * (1 - scale) * (b.x1 - b.x0) / domain.dx;
            const double my = .5 * (1 - scale) * (b.y1 - b.y0) / domain.dy;
            pos = {std::clamp(pos.x, cx - mx, cx + mx), std::clamp(pos.y, cy - my, cy + my)};
            b2PolygonShape shape;
            shape.SetAsBox(float(hx), float(hy));
            shape.m_radius = float(std::min({.5 * b2_linearSlop, .05 * hx, .05 * hy}));
            create(multi::point(domain, pos, n, density, c.temperature[SBX_SABLE] / n, gravity), shape, 0);
        }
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
    void draw(uint8_t *out) const {
        for (const auto &g : grains) {
            const auto *fixture = g.body->GetFixtureList();
            const auto &shape = *static_cast<const b2PolygonShape *>(fixture->GetShape());
            const auto &xf = g.body->GetTransform();
            b2Vec2 vertices[b2_maxPolygonVertices];
            float low = float(domain.ny), high = 0;
            for (int i = 0; i < shape.m_count; ++i) {
                vertices[i] = b2Mul(xf, shape.m_vertices[i]);
                low = std::min(low, vertices[i].y);
                high = std::max(high, vertices[i].y);
            }
            const int y0 = std::max(0, int(std::floor(low * domain.dy - .5)));
            const int y1 = std::min(domain.height - 1, int(std::ceil(high * domain.dy - .5)));
            for (int y = y0; y <= y1; ++y) {
                const double row = (y + .5) / domain.dy;
                double left = domain.nx, right = 0;
                for (int i = 0; i < shape.m_count; ++i) {
                    const auto a = vertices[i], b = vertices[(i + 1) % shape.m_count];
                    if (row < std::min(a.y, b.y) - 1e-5 || row > std::max(a.y, b.y) + 1e-5)
                        continue;
                    if (a.y == b.y) {
                        left = std::min(left, double(std::min(a.x, b.x)));
                        right = std::max(right, double(std::max(a.x, b.x)));
                    } else {
                        const double t = std::clamp((row - a.y) / (b.y - a.y), 0., 1.);
                        const double x = a.x + t * (b.x - a.x);
                        left = std::min(left, x);
                        right = std::max(right, x);
                    }
                }
                int x0 = std::max(0, int(std::floor(left * domain.dx - .5)) - 1);
                int x1 = std::min(domain.width - 1, int(std::ceil(right * domain.dx - .5)) + 1);
                auto inside = [&](int x) {
                    return fixture->TestPoint({float((x + .5) / domain.dx), float(row)});
                };
                while (x0 <= x1 && !inside(x0))
                    ++x0;
                while (x0 <= x1 && !inside(x1))
                    --x1;
                if (x0 <= x1)
                    std::fill_n(out + size_t(y) * domain.width + x0, x1 - x0 + 1, SBX_SABLE);
            }
        }
    }
    size_t size() const { return grains.size(); }
    size_t limit() const { return 4 * domain.initial.size(); }
    template <class F> void temperatures(double gravity, F sample) const {
        for (const auto &g : grains)
            sample(g.temperature(gravity, domain.ny));
    }
    void tally(multi::Budget &b) const {
        for (const auto &g : grains) {
            b.sand += g.pixels * multi::quantum;
            b.energy += g.energy;
        }
    }
};
} // namespace liquid
