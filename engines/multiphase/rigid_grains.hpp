#pragma once
#include "rock.hpp"
#include <Box2D/Box2D.h>
#include <deque>

namespace multi {
inline Vec grainFixtureCentre(const b2Fixture &fixture) {
    const auto *polygon = static_cast<const b2PolygonShape *>(fixture.GetShape());
    const auto p = fixture.GetBody()->GetWorldPoint(polygon->m_centroid);
    return {p.x, p.y};
}

struct Grain {
    b2Body *body;
    int64_t pixels;
    double mass, energy, inertia;
    float fluidContactWeight;
    // Pore water travels with this body. One source water pixel is quantum units.
    int64_t retained = 0, intakeLeft = 0, drainageLeft = 0;
    double surfaceEnergy = 0, poreInertia = 0;
    double compaction = 0, compressiveLoad = 0;

    int64_t capacity() const { return pixels * quantum / 4; }
    uint8_t saturation() const {
        return retained ? uint8_t(std::lround(255. * retained / capacity())) : 0;
    }

    // Pore water is distributed through the aggregate. Solvers already apply
    // fluid traction at the boundary. Binding adds mass at the rigid centre;
    // transferred pore water carries its share of intrinsic angular momentum.
    void transferWater(int64_t amount, double dm, double di, double carriedEnergy,
                       double surfaceChange, b2Vec2 velocity, float spin) {
        const double nextMass = mass + dm;
        b2MassData data;
        body->GetMassData(&data);
        data.I = float(inertia + di + nextMass * data.center.LengthSquared());
        data.mass = float(nextMass);
        body->SetMassData(&data);
        inertia = body->GetInertia() - body->GetMass() * body->GetLocalCenter().LengthSquared();
        body->SetLinearVelocity(velocity);
        body->SetAngularVelocity(spin);
        retained += amount;
        poreInertia = retained ? poreInertia + di : 0.;
        mass = nextMass;
        energy += carriedEnergy;
        surfaceEnergy += surfaceChange;
        if (amount > 0) intakeLeft -= amount;
        else drainageLeft += amount;
    }

    bool contains(Vec position) const {
        const b2Vec2 p{float(position.x), float(position.y)};
        for (auto *f = body->GetFixtureList(); f; f = f->GetNext())
            if (f->TestPoint(p))
                return true;
        return false;
    }
    double temperature(double gravity, int height) const {
        const double kinetic = .5 * (mass * body->GetLinearVelocity().LengthSquared() +
                                     inertia * body->GetAngularVelocity() * body->GetAngularVelocity());
        return (energy - kinetic - surfaceEnergy) / mass - gravity * (height - body->GetWorldCenter().y);
    }
};

// Each convex body carries the area, mass and total energy of its source pixels.
class Grains : public b2ContactListener {
    const multi::Domain &domain;
    b2World &simulation;
    std::deque<Grain> grains; // Bodies retain stable pointers as the brush adds grains.
    const double particleDiameter;
    const bool wetting, footprints;
    uint32_t orientation;
    b2Body* externalBody = nullptr;
    b2PolygonShape prototype;
    float prototypeArea;
    mutable std::vector<std::vector<const Grain *>> bins;
    SbxEnergieMouillage wettingBudget{};
    SbxEnergieAppui loadBudget{};
    struct AppliedLoad {
        Grain *grain;
        b2Vec2 local, startVelocity, force;
    };
    std::vector<AppliedLoad> appliedLoads;
    std::vector<Grain *> supports, loadedGrains;

    // Close intergranular voids irreversibly under compression. The separate
    // micropores carrying bound water keep their capacity and wetting energy.
    // An aggregate retains its dry mass and changes its actual collision shape.
    bool compact(Grain &g, double gravity, double dt) {
        auto *body = g.body;
        const double saturation = double(g.retained) / g.capacity();
        const double available = .20 * (1. - saturation) - g.compaction;
        if (available <= 1e-4) return false;
        float left = float(domain.nx), right = 0;
        for (auto *f = body->GetFixtureList(); f; f = f->GetNext()) {
            left = std::min(left, f->GetAABB(0).lowerBound.x);
            right = std::max(right, f->GetAABB(0).upperBound.x);
        }
        const double pressure = g.compressiveLoad / std::max(1. / domain.dx, double(right - left));
        const double yield = .25 * density * gravity * (1. + saturation);
        if (pressure <= yield) return false;
        const double strain = available * std::min(1., 2. * dt * (1. - yield / pressure));
        if (strain < 1e-5) return false;
        const float scale = float(1. - strain / (1. - g.compaction));
        const float lengthScale = std::sqrt(scale);
        const b2Vec2 centre = body->GetLocalCenter();
        auto shrink = [&](b2PolygonShape &shape) {
            // Contract each convex part about its own centre. The new shape is
            // contained in the old one even next to a thin wall or an actor.
            for (int i = 0; i < shape.m_count; ++i)
                shape.m_vertices[i] = shape.m_centroid + lengthScale * (shape.m_vertices[i] - shape.m_centroid);
            shape.m_radius *= lengthScale;
        };
        // Check the mechanical work before changing a rapidly spinning clod.
        // Its angular momentum is preserved as the moment of inertia shrinks.
        double newDryInertia = 0;
        for (auto *f = body->GetFixtureList(); f; f = f->GetNext()) {
            auto shape = *static_cast<const b2PolygonShape *>(f->GetShape());
            shrink(shape);
            b2MassData data;
            shape.ComputeMass(&data, f->GetDensity() / scale);
            newDryInertia += data.I + data.mass * (centre.LengthSquared() - 2 * b2Dot(centre, data.center));
        }
        const double inertiaScale = newDryInertia / (g.inertia - g.poreInertia);
        if (!(inertiaScale > 0) || !std::isfinite(inertiaScale)) return false;
        const double spin = body->GetAngularVelocity();
        const double spinWork = .5 * g.inertia * spin * spin * (1. / inertiaScale - 1.);
        const double work = pressure * strain * g.pixels / domain.area;
        if (spinWork > work) return false;
        double perimeter = 0;
        for (auto *f = body->GetFixtureList(); f; f = f->GetNext()) {
            auto &shape = *static_cast<b2PolygonShape *>(f->GetShape());
            shrink(shape);
            f->SetDensity(f->GetDensity() / scale);
            if (particleDiameter > 0)
                for (int j = 0; j < shape.m_count; ++j)
                    perimeter += (shape.m_vertices[j] - shape.m_vertices[(j + 1) % shape.m_count]).Length();
        }
        b2MassData data;
        body->GetMassData(&data);
        data.I = float(g.inertia * inertiaScale + data.mass * centre.LengthSquared());
        body->SetMassData(&data);
        const double oldInertia = g.inertia;
        g.inertia = body->GetInertia() - body->GetMass() * centre.LengthSquared();
        g.poreInertia *= inertiaScale;
        body->SetAngularVelocity(float(spin * oldInertia / g.inertia));
        body->SetTransform(body->GetPosition(), body->GetAngle()); // synchronize resized collision proxies
        body->SetAwake(true);
        g.compaction += strain;
        if (particleDiameter > 0) {
            const double area = (1. - g.compaction) * g.pixels / domain.area;
            const double halo = .5 * perimeter * particleDiameter + pi * particleDiameter * particleDiameter / 3.;
            g.fluidContactWeight = float(std::min(1., area / halo));
        }
        g.energy += work;
        loadBudget.external_work += work;
        loadBudget.kinetic += spinWork;
        loadBudget.thermal += work - spinWork;
        return true;
    }

    // Integral of suction = gravity * capillary head * (1 - saturation).
    // Energy is zero when dry. Filling consumes a finite surface-energy reserve.
    double surfaceChange(const Grain &g, int64_t amount, double gravity) const {
        const double dm = double(amount) / (quantum * domain.area);
        return -1.5 * gravity * dm * (1. - (g.retained + .5 * amount) / g.capacity());
    }

    bool bind(Grain &to, int64_t q, double dm, double energy, Vec velocity, double sourceY,
              double gravity, Grain *from = nullptr) {
        const double targetSurface = surfaceChange(to, q, gravity);
        const double sourceSurface = from ? surfaceChange(*from, -q, gravity) : 0.;
        const double potential = dm * gravity * (sourceY - to.body->GetWorldCenter().y);
        const double released = -potential - targetSurface - sourceSurface;
        if (released < 0.) return false;

        const auto targetVelocity = to.body->GetLinearVelocity();
        const Vec slip = velocity - Vec{targetVelocity.x, targetVelocity.y};
        const double massFraction = dm / (to.mass + dm);
        const b2Vec2 newVelocity{float(targetVelocity.x + massFraction * slip.x),
                                 float(targetVelocity.y + massFraction * slip.y)};
        const double dryMass = to.mass - double(to.retained) / (quantum * domain.area);
        const double addedInertia = from ? from->poreInertia * (double(q) / from->retained)
                                         : dm * (to.inertia - to.poreInertia) / dryMass;
        const double incomingSpin = from ? from->body->GetAngularVelocity() : 0.;
        const double spin = to.body->GetAngularVelocity();
        const double slipSpin = incomingSpin - spin;
        const double inertiaFraction = addedInertia / (to.inertia + addedInertia);
        // The kinetic energy converted into sensible heat follows the two
        // reduced masses, independently of gravity and the wetting potential.
        const double dissipated = .5 * (to.mass * massFraction * dot(slip, slip) +
                                        to.inertia * inertiaFraction * slipSpin * slipSpin);
        if (from) {
            energy = dm * (from->temperature(gravity, domain.ny) + gravity * (domain.ny - sourceY) +
                           .5 * dot(velocity, velocity)) + .5 * addedInertia * incomingSpin * incomingSpin -
                     sourceSurface;
            from->transferWater(-q, -dm, -addedInertia, -energy, sourceSurface,
                                from->body->GetLinearVelocity(), float(incomingSpin));
        }
        to.transferWater(q, dm, addedInertia, energy, targetSurface, newVelocity,
                         float(spin + inertiaFraction * slipSpin));
        wettingBudget.potential += potential;
        wettingBudget.kinetic -= dissipated;
        wettingBudget.surface += targetSurface + sourceSurface;
        wettingBudget.thermal += released + dissipated;
        return true;
    }

    void PreSolve(b2Contact *contact, const b2Manifold *) override {
        if (!wetting)
            return;
        auto *a = static_cast<Grain *>(contact->GetFixtureA()->GetBody()->GetUserData());
        auto *b = static_cast<Grain *>(contact->GetFixtureB()->GetBody()->GetUserData());
        if (!a || !b)
            return;
        // An intermediate saturation gives the strongest capillary bridges.
        // The extra resistance acts only while the sand surfaces touch.
        const double s = .5 * (double(a->retained) / a->capacity() + double(b->retained) / b->capacity());
        contact->SetFriction(float(friction * (1. + 2.8 * s * (1. - s))));
    }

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
        grains.push_back({nullptr, p.pixels, p.mass, p.energy, 0, 0});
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
        // A fluid centre samples the exterior of the convex solid. The
        // integral of the linear contact kernel in that exterior shell is
        // P*D/2 + pi*D²/3. Its interior already excludes the fluid.
        double perimeter = 0;
        for (int i = 0; i < shape.m_count; ++i)
            perimeter += (shape.m_vertices[i] - shape.m_vertices[(i + 1) % shape.m_count]).Length();
        const double halo =
            .5 * perimeter * particleDiameter + multi::pi * particleDiameter * particleDiameter / 3.;
        grain.fluidContactWeight = halo > 0 ? float(std::min(1., data.mass / halo)) : 1.f;
        grain.body = body;
        grain.inertia = body->GetInertia() - body->GetMass() * body->GetLocalCenter().LengthSquared();
        body->SetUserData(&grain);
    }

  public:
    static constexpr double density = 2.65;
    static constexpr float friction = .82f;

    Grains(const multi::Domain &d, b2World &world, uint32_t seed, double diameter, bool absorb = false,
           bool trackLoads = false)
        : domain(d), simulation(world), particleDiameter(diameter), wetting(absorb), footprints(trackLoads), orientation(seed),
          bins(d.nx * d.ny) {
        const b2Vec2 vertices[] = {{-.55f, -.25f}, {-.32f, -.48f}, {.42f, -.40f},
                                   {.55f, .25f},   {.32f, .48f},   {-.42f, .40f}};
        prototype.Set(vertices, 6);
        b2MassData data;
        prototype.ComputeMass(&data, 1.f);
        prototypeArea = data.mass;
        simulation.SetContactListener(this);
    }
    ~Grains() override { simulation.SetContactListener(nullptr); }
    bool absorbs() const { return wetting; }
    SbxEnergieMouillage wettingEnergy() const { return wettingBudget; }
    SbxEnergieAppui sandLoadEnergy() const { return loadBudget; }

    int loadSand(const SbxAppuiSable *loads, int count, double gravity, double dt) {
        if (!footprints || !loads || count <= 0) return 0;
        int accepted = 0;
        reindex();
        for (int i = 0; i < count; ++i) {
            const auto &s = loads[i];
            if (s.x0 < 0 || s.x1 > domain.width || s.x0 >= s.x1 || s.y < 0 || s.y >= domain.height ||
                !std::isfinite(s.pression) || s.pression <= 0 || s.sens < -1 || s.sens > 1) continue;
            supports.assign(s.x1 - s.x0, nullptr);
            const double headPixels = std::min(double(domain.height), double(s.pression) * domain.height);
            const int reach = std::min(domain.height - s.y, int(std::ceil(headPixels)));
            const double pressure = headPixels / domain.dy * density * gravity;
            for (int x = s.x0; x < s.x1; ++x) {
                const int target = s.y * domain.width + x;
                if (domain.blocked(target)) continue;
                if (s.y > 0) {
                    const int above = target - domain.width;
                    // A host foot itself can occupy the pixel above the sand.
                    // Rock or another sand layer here intercepts the pressure.
                    if (domain.rock[above] || (!domain.body(above) && at(domain.position(x, s.y - 1))))
                        continue;
                }
                if (const auto *g = at(domain.position(x, s.y)))
                    supports[x - s.x0] = static_cast<Grain *>(g->body->GetUserData());
            }
            for (int start = s.x0; start < s.x1;) {
                if (!supports[start - s.x0]) { ++start; continue; }
                int end = start + 1;
                while (end < s.x1 && supports[end - s.x0]) ++end;
                const double footWidth = end - start;
                for (int x = start; x < end; ++x) {
                    Grain *previous = nullptr;
                    for (int depth = 0; depth < reach; ++depth) {
                        const int y = s.y + depth;
                        if (domain.blocked(y * domain.width + x)) break;
                        const auto *hit = at(domain.position(x, y));
                        if (!hit) break; // an air gap or a fluid cell cannot carry grain contact stress
                        auto *grain = static_cast<Grain *>(hit->body->GetUserData());
                        if (grain == previous) continue;
                        previous = grain;
                        if (!grain->compressiveLoad) loadedGrains.push_back(grain);
                        // The stress spreads from the exposed part of the footprint.
                        grain->compressiveLoad += pressure / domain.dx * footWidth / (footWidth + depth) *
                                                  (1. - depth / headPixels);
                    }
                }
                start = end;
            }
            bool touched = false;
            for (int x = s.x0; x < s.x1;) {
                const int start = x;
                auto *grain = supports[x++ - s.x0];
                while (x < s.x1 && supports[x - s.x0] == grain) ++x;
                if (!grain) continue;
                const double width = (x - start) / domain.dx;
                const double normal = std::min(s.pression * density * gravity * domain.ny * width,
                                               grain->mass * b2_maxTranslation / (dt * dt));
                const b2Vec2 force{float(-.25 * s.sens * normal), float(normal)};
                const b2Vec2 point{float(.5 * (start + x) / domain.dx), float((s.y + .5) / domain.dy)};
                appliedLoads.push_back({grain, grain->body->GetLocalPoint(point), {}, force});
                touched = true;
            }
            accepted += touched;
        }
        return accepted;
    }

    bool prepareLoads(double gravity, double dt) {
        if (appliedLoads.empty()) return false;
        bool resized = false;
        for (auto *g : loadedGrains) {
            resized |= compact(*g, gravity, dt);
            g->compressiveLoad = 0;
        }
        loadedGrains.clear();
        for (auto &load : appliedLoads) {
            auto *body = load.grain->body;
            load.startVelocity = body->GetLinearVelocityFromLocalPoint(load.local);
            body->ApplyForce(load.force, body->GetWorldPoint(load.local), true);
        }
        return resized;
    }

    void finishLoads(double dt) {
        for (const auto &load : appliedLoads) {
            // Integrate the mechanical work using the contact velocity on both
            // sides of the momentum solve. A stationary support does no work.
            const auto v = load.grain->body->GetLinearVelocityFromLocalPoint(load.local);
            const double work = .5 * dt * b2Dot(load.force, load.startVelocity + v);
            load.grain->energy += work;
            loadBudget.external_work += work;
            loadBudget.kinetic += work;
        }
        appliedLoads.clear();
    }

    template <class Visible> void beginWetting(double gravity, Visible visible) {
        for (auto &g : grains) {
            const auto rate = std::max<int64_t>(1, g.capacity() / 16);
            g.intakeLeft = std::min(rate, g.capacity() - g.retained);
            g.drainageLeft = std::min(rate, g.retained);
        }
        // Redistribute existing pore water across real contacts. The initial
        // donation budget prevents newly received water from crossing a whole
        // bed in one step.
        for (auto *c = simulation.GetContactList(); c; c = c->GetNext()) {
            if (!c->IsTouching() || !c->GetManifold()->pointCount) continue;
            auto *from = static_cast<Grain *>(c->GetFixtureA()->GetBody()->GetUserData());
            auto *to = static_cast<Grain *>(c->GetFixtureB()->GetBody()->GetUserData());
            if (!from || !to || (!from->retained && !to->retained)) continue;
            double gap = double(from->retained) / from->capacity() - double(to->retained) / to->capacity();
            if (gap < 0) { std::swap(from, to); gap = -gap; }
            const double equalise = gap / (1. / from->capacity() + 1. / to->capacity());
            const auto q = std::min({from->drainageLeft, to->intakeLeft, int64_t(.25 * equalise)});
            if (!q) continue;
            b2WorldManifold m;
            c->GetWorldManifold(&m);
            const auto point = m.points[0];
            // Box2D's contact tolerance can exceed a thin pixel wall. Check
            // the pore path from each convex piece through the contact itself.
            const Vec contact{point.x, point.y};
            if (!visible(grainFixtureCentre(*c->GetFixtureA()), contact) ||
                !visible(grainFixtureCentre(*c->GetFixtureB()), contact)) continue;
            const double dm = double(q) / (quantum * domain.area);
            const auto v = from->body->GetLinearVelocity();
            bind(*to, q, dm, 0., {v.x, v.y}, from->body->GetWorldCenter().y, gravity, from);
        }
    }

    // Restrict pickup to the actual fixture surface reached by a water
    // parcel. The visibility test uses each solver's impermeable geometry.
    template <class Visible> Grain *touching(Vec p, double radius, Visible visible) const {
        struct Query : b2QueryCallback {
            b2Vec2 point;
            float distance;
            Visible &visible;
            Grain *grain = nullptr;
            Query(Vec p, double radius, Visible &clear)
                : point(float(p.x), float(p.y)), distance(float(radius)), visible(clear) {}
            bool ShouldQueryParticleSystem(const b2ParticleSystem *) override { return false; }
            bool ReportFixture(b2Fixture *f) override {
                auto *body = f->GetBody();
                auto *g = static_cast<Grain *>(body->GetUserData());
                if (!g) return true;
                float d;
                b2Vec2 normal;
                f->GetShape()->ComputeDistance(body->GetTransform(), point, &d, &normal, 0);
                d = std::max(0.f, d);
                if (d >= distance) return true;
                const auto surface = point - d * normal;
                const Vec contact{surface.x, surface.y};
                if (visible(Vec{point.x, point.y}, contact) && visible(contact, grainFixtureCentre(*f))) {
                    distance = d;
                    grain = g;
                }
                return true;
            }
        } query(p, radius, visible);
        b2AABB bounds;
        bounds.lowerBound.Set(float(p.x - radius), float(p.y - radius));
        bounds.upperBound.Set(float(p.x + radius), float(p.y + radius));
        simulation.QueryAABB(&query, bounds);
        return query.grain;
    }

    bool absorbVolume(Grain &grain, int64_t q, double dm, double energy, Vec velocity,
                      double sourceY, double gravity) {
        return bind(grain, q, dm, energy, velocity, sourceY, gravity);
    }
    template <class Parcel>
    bool absorbParcel(Grain &grain, Parcel &water, Vec velocity, Vec position, double gravity) {
        const auto available = int64_t(std::llround(water.pixels * quantum));
        const auto q = std::min(available, grain.intakeLeft);
        if (!q) return false;
        const double share = double(q) / available;
        const double dm = water.mass * share, energy = water.energy * share;
        if (!absorbVolume(grain, q, dm, energy, velocity, position.y, gravity)) return false;
        water.pixels -= double(q) / quantum;
        water.mass -= dm;
        water.energy -= energy;
        return q == available;
    }

    int64_t boundWater() const {
        int64_t total = 0;
        for (const auto &g : grains) total += g.retained;
        return total;
    }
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
    void fitted(const SourceBatch &source, double gravity) {
        // Fit each grain inside the source pixels of its own cell. A flat bed
        // tiles edge to edge, including the partially filled row at its surface.
        const auto &b = source.bounds;
        const int n = source.count;
        const double scale = std::sqrt(double(n) / ((b.x1 - b.x0) * (b.y1 - b.y0)));
        const double hx = .5 * scale * (b.x1 - b.x0) / domain.dx;
        const double hy = .5 * scale * (b.y1 - b.y0) / domain.dy;
        auto pos = source.sum / n;
        // Limit the shift about the true centroid to the unoccupied width.
        const double cx = .5 * (b.x0 + b.x1) / domain.dx, cy = .5 * (b.y0 + b.y1) / domain.dy;
        const double mx = .5 * (1 - scale) * (b.x1 - b.x0) / domain.dx;
        const double my = .5 * (1 - scale) * (b.y1 - b.y0) / domain.dy;
        pos = {std::clamp(pos.x, cx - mx, cx + mx), std::clamp(pos.y, cy - my, cy + my)};
        b2PolygonShape shape;
        shape.SetAsBox(float(hx), float(hy));
        shape.m_radius = float(std::min({.5 * b2_linearSlop, .05 * hx, .05 * hy}));
        create(multi::point(domain, pos, n, density, source.heat / n, gravity), shape, 0);
    }

  private:
    // A long layer only a few cells thick would otherwise consist of a handful
    // of broad, aligned faces. Count the local span on both axes to identify it.
    static bool thinLayer(const std::vector<SourceBatch> &cells, int cols, int rows, int x, int y) {
        constexpr int widthLimit = 4;
        struct Span {
            int cells;
            bool freeEnds;
        };
        auto span = [&](int vx, int vy) {
            Span result{1, true};
            for (int direction : {-1, 1}) {
                int i = x + direction * vx, j = y + direction * vy;
                while (i >= 0 && i < cols && j >= 0 && j < rows) {
                    if (!cells[j * cols + i].count)
                        break;
                    if (++result.cells > widthLimit)
                        return result;
                    i += direction * vx;
                    j += direction * vy;
                }
                // The world edge or a rock partition supports that side of a bed.
                if (i < 0 || i >= cols || j < 0 || j >= rows)
                    result.freeEnds = false;
            }
            return result;
        };
        const Span horizontal = span(1, 0), vertical = span(0, 1);
        return (horizontal.freeEnds && horizontal.cells <= widthLimit && vertical.cells > widthLimit) ||
               (vertical.freeEnds && vertical.cells <= widthLimit && horizontal.cells > widthLimit);
    }
    void subdivide(const SourceBatch &cell, const SbxScene &scene, std::vector<SourceBatch> &inputs,
                   int group, int startX, int startY, int divisions) const {
        std::vector<SourceBatch> fine(divisions * divisions);
        const auto bounds = cell.bounds;
        for (int y = bounds.y0; y < bounds.y1; ++y)
            for (int x = bounds.x0; x < bounds.x1; ++x) {
                const size_t i = size_t(y) * domain.width + x;
                if (scene.materiaux[i] != SBX_SABLE)
                    continue;
                const auto p = domain.position(x, y);
                const int col = std::clamp((int(p.x * divisions) - startX * divisions) / group, 0,
                                           divisions - 1),
                          row = std::clamp((int(p.y * divisions) - startY * divisions) / group, 0,
                                           divisions - 1);
                fine[row * divisions + col].add(x, y, p, scene.temperature ? scene.temperature[i] : 200);
            }
        for (const auto &part : fine)
            if (part.count)
                inputs.push_back(part);
    }

  public:
    void load(const SbxScene &scene, const RockLayout &rock, double gravity, int group = 1,
              int divisions = 3) {
        // A cell can contain grains on both sides of the same thin wall.
        std::vector<SourceBatch> inputs;
        for (const auto r : rock.open) {
            const int first = domain.index(domain.position(r.x0, r.y0));
            const int last = domain.index(domain.position(r.x1 - 1, r.y1 - 1));
            const int x0 = first % domain.nx, y0 = first / domain.nx;
            const int cols = (last % domain.nx - x0) / group + 1, rows = (last / domain.nx - y0) / group + 1;
            std::vector<SourceBatch> cells(cols * rows);
            for (int y = r.y0; y < r.y1; ++y)
                for (int x = r.x0; x < r.x1; ++x) {
                    const size_t i = size_t(y) * domain.width + x;
                    if (scene.materiaux[i] != SBX_SABLE)
                        continue;
                    const auto p = domain.position(x, y);
                    const int k = domain.index(p);
                    cells[(k / domain.nx - y0) / group * cols + (k % domain.nx - x0) / group].add(
                        x, y, p, scene.temperature ? scene.temperature[i] : 200);
                }
            for (int i = 0; i < cols * rows; ++i) {
                const auto &cell = cells[i];
                if (!cell.count)
                    continue;
                if (thinLayer(cells, cols, rows, i % cols, i / cols))
                    subdivide(cell, scene, inputs, group, x0 + (i % cols) * group, y0 + (i / cols) * group,
                              divisions);
                else
                    inputs.push_back(cell);
            }
        }
        for (const auto &c : inputs)
            fitted(c, gravity);
    }
    void reindex() const {
        for (auto &bin : bins)
            bin.clear();
        for (const auto &g : grains) {
            b2AABB bounds;
            const auto &xf = g.body->GetTransform();
            auto *fixture = g.body->GetFixtureList();
            fixture->GetShape()->ComputeAABB(&bounds, xf, 0);
            for (fixture = fixture->GetNext(); fixture; fixture = fixture->GetNext()) {
                b2AABB part;
                fixture->GetShape()->ComputeAABB(&part, xf, 0);
                bounds.Combine(part);
            }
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
        for (const Grain *grain : bins[domain.index(pos)])
            if (grain->contains(pos))
                return grain;
        return nullptr;
    }

  private:
    void drawFixture(const b2Fixture *fixture, uint8_t *out, uint8_t value) const {
        const auto &shape = *static_cast<const b2PolygonShape *>(fixture->GetShape());
        const auto &xf = fixture->GetBody()->GetTransform();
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
                std::fill_n(out + size_t(y) * domain.width + x0, x1 - x0 + 1, value);
        }
    }

  public:
    void draw(uint8_t *out) const {
        for (const auto &g : grains)
            for (auto *f = g.body->GetFixtureList(); f; f = f->GetNext())
                drawFixture(f, out, SBX_SABLE);
    }
    void readSaturation(uint8_t *out) const {
        std::fill_n(out, domain.rock.size(), 0);
        if (!wetting) return;
        // at() returns the first grain in overlapping contours.
        for (auto it = grains.rbegin(); it != grains.rend(); ++it)
            for (auto *f = it->body->GetFixtureList(); f; f = f->GetNext())
                drawFixture(f, out, it->saturation());
        if (domain.hasRock)
            for (size_t i = 0; i < domain.rock.size(); ++i)
                if (domain.rock[i]) out[i] = 0;
        for (int p : domain.displacement.volume.pixels()) out[p] = 0;
    }
    const Grain *paint(const std::vector<PixelRect> &rects, double gravity, double temp) {
        int64_t count = 0;
        Vec sum{};
        for (const auto &r : rects) {
            const int64_t n = int64_t(r.x1 - r.x0) * (r.y1 - r.y0);
            sum += Vec{.5 * (r.x0 + r.x1) / domain.dx, .5 * (r.y0 + r.y1) / domain.dy} * double(n);
            count += n;
        }
        const Vec center = sum / double(count);
        const auto p = point(domain, center, count, density, temp, gravity);
        b2BodyDef def;
        def.type = b2_dynamicBody;
        def.position.Set(float(center.x), float(center.y));
        grains.push_back({nullptr, count, p.mass, p.energy, 0, 1});
        auto &g = grains.back();
        g.body = simulation.CreateBody(&def);
        for (const auto &r : rects) {
            const double hx = .5 * (r.x1 - r.x0) / domain.dx, hy = .5 * (r.y1 - r.y0) / domain.dy;
            const b2Vec2 offset{float(.5 * (r.x0 + r.x1) / domain.dx - center.x),
                                float(.5 * (r.y0 + r.y1) / domain.dy - center.y)};
            b2PolygonShape shape;
            shape.SetAsBox(float(hx), float(hy), offset, 0);
            shape.m_radius = float(std::min({.5 * b2_linearSlop, .05 * hx, .05 * hy}));
            b2FixtureDef fixture;
            fixture.shape = &shape;
            fixture.density = float(density);
            fixture.friction = friction;
            g.body->CreateFixture(&fixture);
        }
        g.inertia = g.body->GetInertia() - g.body->GetMass() * g.body->GetLocalCenter().LengthSquared();
        g.body->SetUserData(&g);
        return &g;
    }
    template <class F> void forEach(F apply) {
        for (auto &grain : grains)
            apply(grain);
    }
    // Replace only the externally driven boundary fixtures. The existing
    // grains keep their masses, impulses, contact geometry and thermal state.
    void updateBodies(multi::Domain &d, double gravity) {
        if (externalBody) {
            simulation.DestroyBody(externalBody);
            externalBody = nullptr;
        }
        const auto &pixels = d.displacement.volume.pixels();
        if (pixels.empty()) return;
        b2BodyDef def;
        externalBody = simulation.CreateBody(&def);
        // Combine equal horizontal runs on consecutive rows into one rectangle.
        std::vector<PixelRect> rects;
        std::vector<size_t> previous, current;
        for (size_t i = 0; i < pixels.size();) {
            const int y = pixels[i] / d.width;
            current.clear();
            size_t j = 0;
            while (i < pixels.size() && pixels[i] / d.width == y) {
                const int start = pixels[i++] % d.width;
                int end = start + 1;
                while (i < pixels.size() && end < d.width && pixels[i] == y * d.width + end) {
                    ++end;
                    ++i;
                }
                while (j < previous.size() && rects[previous[j]].x0 < start)
                    ++j;
                if (j < previous.size()) {
                    auto &r = rects[previous[j]];
                    if (r.x0 == start && r.x1 == end && r.y1 == y) {
                        ++r.y1;
                        current.push_back(previous[j++]);
                        continue;
                    }
                }
                current.push_back(rects.size());
                rects.push_back({start, y, end, y + 1});
            }
            previous.swap(current);
        }
        for (const auto &r : rects) {
            b2PolygonShape shape;
            shape.SetAsBox(float((r.x1 - r.x0) / (2 * d.dx)), float((r.y1 - r.y0) / (2 * d.dy)),
                           {float((r.x0 + r.x1) / (2 * d.dx)), float((r.y0 + r.y1) / (2 * d.dy))}, 0);
            shape.m_radius = 0;
            externalBody->CreateFixture(&shape, 0);
        }
        forEach([&](Grain &g) {
            const auto before = g.body->GetPosition();
            Vec pos{before.x, before.y};
            d.projectOutside(pos);
            if (pos.x == before.x && pos.y == before.y) return;
            g.body->SetTransform({float(pos.x), float(pos.y)}, g.body->GetAngle());
            g.body->SetAwake(true);
            g.energy += g.mass * gravity * (before.y - pos.y);
        });
    }
    void addWalls(const RockLayout &rock) {
        b2BodyDef def;
        b2Body *body = simulation.CreateBody(&def);
        auto box = [&](double x, double y, double hx, double hy) {
            b2PolygonShape shape;
            shape.SetAsBox(float(hx), float(hy), {float(x), float(y)}, 0);
            b2FixtureDef fixture;
            fixture.shape = &shape;
            fixture.friction = friction;
            body->CreateFixture(&fixture);
        };
        const double w = domain.nx, h = domain.ny;
        box(-.5, h / 2, .5, h / 2 + 1);
        box(w + .5, h / 2, .5, h / 2 + 1);
        box(w / 2, -.5, w / 2, .5);
        box(w / 2, h + .5, w / 2, .5);
        for (auto r : rock.solid)
            box(.5 * (r.x0 + r.x1) / domain.dx, .5 * (r.y0 + r.y1) / domain.dy,
                .5 * (r.x1 - r.x0) / domain.dx, .5 * (r.y1 - r.y0) / domain.dy);
    }
    size_t size() const { return grains.size(); }
    template <class F> void visit(F sample) const {
        for (const auto &g : grains) {
            const auto p = g.body->GetWorldCenter();
            sample(multi::Vec{p.x, p.y}, g.pixels);
        }
    }
    size_t limit() const { return std::max(4 * domain.initial.size(), grains.size()); }
    template <class F> void temperatures(double gravity, F sample) const {
        for (const auto &g : grains)
            sample(g.temperature(gravity, domain.ny));
    }
    void tally(multi::Budget &b) const {
        for (const auto &g : grains) {
            b.sand += g.pixels * multi::quantum;
            b.water += g.retained;
            b.energy += g.energy;
        }
    }
};
} // namespace multi
