#include "eng/physics/Physics.h"

#include <PxPhysicsAPI.h>
#include <geometry/PxGeometryQuery.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace eng::physics {
namespace {

using namespace physx;

struct Errors final : PxErrorCallback {
    void reportError(PxErrorCode::Enum code, const char* message, const char* file, int line) override {
        if (code != PxErrorCode::eDEBUG_INFO) std::fprintf(stderr, "[physics] %s (%s:%d)\n", message, file, line);
    }
};
// One for the whole program, and never taken down: worlds can outlive main's statics.
struct Library {
    PxDefaultAllocator memory;
    Errors errors;
    PxFoundation* foundation = PxCreateFoundation(PX_PHYSICS_VERSION, memory, errors);
    PxPhysics* physics = foundation ? PxCreatePhysics(PX_PHYSICS_VERSION, *foundation, PxTolerancesScale()) : nullptr;
    PxDefaultCpuDispatcher* here = physics ? PxDefaultCpuDispatcherCreate(0) : nullptr;  // no threads: the caller's does it
};
Library& library() {
    static Library* l = new Library;
    if (!l->here) std::fprintf(stderr, "[physics] PhysX couldn't start\n"), std::abort();
    return *l;
}

PxVec3 px(glm::vec3 v) { return {v.x, v.y, v.z}; }
glm::vec3 from(const PxVec3& v) { return {v.x, v.y, v.z}; }
const PxQuat kUpright(0.0f, 0.0f, 0.70710678f, 0.70710678f);  // (PhysX's capsules lie along x)
PxGeometryHolder shapeOf(const Shape& s) {
    if (s.kind == Shape::Ball) return PxGeometryHolder(PxSphereGeometry(s.half.x));
    if (s.kind == Shape::Capsule) return PxGeometryHolder(PxCapsuleGeometry(s.half.x, std::max(s.half.y - s.half.x, 1e-4f)));
    return PxGeometryHolder(PxBoxGeometry(px(s.half)));
}
// Where it is, from `origin`: small numbers are exact ones.
PxTransform poseOf(const Shape& s, const Pose& p, glm::vec3 origin = glm::vec3(0.0f)) {
    PxQuat q(p.turn.x, p.turn.y, p.turn.z, p.turn.w);
    if (s.kind == Shape::Capsule) q = q * kUpright;
    return {px(p.pos - origin), q};
}

// How far anything of it is from its middle.
float reach(const Shape& s) { return s.kind == Shape::Ball ? s.half.x : s.kind == Shape::Capsule ? s.half.y : glm::length(s.half); }
Shape grown(Shape s, float by) {
    s.half += by;
    return s;
}

}  // namespace

bool touches(const Solid& a, const Solid& b) {
    library();
    return PxGeometryQuery::overlap(shapeOf(a.shape).any(), poseOf(a.shape, a.pose, a.pose.pos), shapeOf(b.shape).any(), poseOf(b.shape, b.pose, a.pose.pos));
}

Hit sweep(const Solid& mover, glm::vec3 delta, std::span<const Solid> solids) {
    library();
    Hit best;
    const float far = glm::length(delta);
    best.distance = far;
    if (far < 1e-9f) return best;
    const PxVec3 way = px(delta / far);
    const PxGeometryHolder shape = shapeOf(mover.shape);
    const PxTransform at = poseOf(mover.shape, mover.pose, mover.pose.pos);
    // (Not ePRECISE_SWEEP: for a capsule against a box it misses hits outright.)
    const float wide = reach(mover.shape) + 0.01f;
    for (size_t i = 0; i < solids.size(); ++i) {
        if (glm::length(solids[i].pose.pos - mover.pose.pos) > far + wide + reach(solids[i].shape)) continue;
        const PxGeometryHolder other = shapeOf(solids[i].shape);
        const PxTransform there = poseOf(solids[i].shape, solids[i].pose, mover.pose.pos);
        PxGeomSweepHit h;
        if (!PxGeometryQuery::sweep(way, far, shape.any(), at, other.any(), there, h, PxHitFlag::eNORMAL)) continue;
        bool inside = h.distance <= 0.0f;
        if (inside) {  // (a sweep doesn't say which way is out)
            float deep = 0.0f;
            if (!PxGeometryQuery::computePenetration(h.normal, deep, shape.any(), at, other.any(), there)) continue;
            if (h.normal.dot(way) > -1e-4f) continue;  // leaving it, or going by
        }
        const float d = inside ? 0.0f : h.distance;
        if (best.hit && d >= best.distance) continue;
        best = {true, d, from(h.normal), inside, int(i)};
    }
    return best;
}

Slide slide(const Solid& mover, glm::vec3 delta, std::span<const Solid> solids, float skin) {
    Slide out;
    Solid now = mover;
    now.shape = grown(mover.shape, skin);  // what moves is a skin bigger than it is
    // Rounding can leave that skin a hair inside something: out of it first. (Really inside, it's left where it is.)
    const float wide = reach(now.shape);
    const PxGeometryHolder shape = shapeOf(now.shape);
    for (const Solid& s : solids) {
        if (glm::length(s.pose.pos - now.pose.pos) > wide + reach(s.shape)) continue;
        PxVec3 way;
        float deep = 0.0f;
        if (PxGeometryQuery::computePenetration(way, deep, shape.any(), poseOf(now.shape, now.pose, mover.pose.pos), shapeOf(s.shape).any(), poseOf(s.shape, s.pose, mover.pose.pos)) && deep > 0.0f && deep < skin)
            now.pose.pos += from(way) * deep, out.moved += from(way) * deep;
    }
    glm::vec3 left = delta;
    while (out.hits < 4) {
        const float far = glm::length(left);
        if (far < 1e-6f) break;
        const glm::vec3 way = left / far;
        const Hit h = sweep(now, left, solids);
        const float go = h.hit ? std::max(0.0f, h.distance - skin * 0.1f) : far;
        now.pose.pos += way * go, out.moved += way * go;
        if (!h.hit) break;
        out.normals[out.hits++] = h.normal;
        left = way * (far - go);
        left -= h.normal * std::min(0.0f, glm::dot(left, h.normal));
        for (int i = 0; i + 1 < out.hits; ++i)  // in a corner: along the crease of the two, or nowhere
            if (glm::dot(left, out.normals[i]) < -1e-6f) {
                const glm::vec3 crease = glm::cross(out.normals[i], h.normal);
                const float l = glm::length(crease);
                left = l > 1e-3f ? crease / l * glm::dot(left, crease / l) : glm::vec3(0.0f);
            }
        if (glm::dot(left, delta) <= 0.0f) break;  // never back the way it came
    }
    return out;
}

// Everything meets everything, and quick things are followed all the way.
PxFilterFlags meets(PxFilterObjectAttributes, PxFilterData, PxFilterObjectAttributes, PxFilterData, PxPairFlags& pair, const void*, PxU32) {
    pair = PxPairFlag::eCONTACT_DEFAULT | PxPairFlag::eDETECT_CCD_CONTACT;
    return PxFilterFlag::eDEFAULT;
}

struct World::Impl {
    PxScene* scene = nullptr;
    std::map<BodyId, PxRigidActor*> all;  // in order
    std::map<std::pair<float, float>, PxMaterial*> materials;
    std::vector<PxHeightField*> grounds;
    BodyId next = 1;
    int moving = 0;

    explicit Impl(glm::vec3 gravity) {
        PxSceneDesc d(library().physics->getTolerancesScale());
        d.gravity = px(gravity);
        d.cpuDispatcher = library().here;
        d.filterShader = meets;
        d.flags |= PxSceneFlag::eENABLE_ENHANCED_DETERMINISM | PxSceneFlag::eENABLE_CCD;
        d.broadPhaseType = PxBroadPhaseType::ePABP;
        scene = library().physics->createScene(d);
    }
    ~Impl() {
        for (auto& [id, a] : all) a->release();
        scene->release();
        for (auto& [k, m] : materials) m->release();
        for (PxHeightField* g : grounds) g->release();
    }
    PxMaterial& material(float friction, float bounce) {
        PxMaterial*& m = materials[{friction, bounce}];
        if (!m) m = library().physics->createMaterial(friction, friction, bounce);
        return *m;
    }
    BodyId keep(PxRigidActor* a) {
        scene->addActor(*a);
        all[next] = a;
        return next++;
    }
    PxRigidActor* find(BodyId id) const {
        const auto it = all.find(id);
        return it == all.end() ? nullptr : it->second;
    }
    PxRigidDynamic* mover(BodyId id) const {
        PxRigidActor* a = find(id);
        return a ? a->is<PxRigidDynamic>() : nullptr;
    }
};

World::World(glm::vec3 gravity) : m(std::make_unique<Impl>(gravity)) {}
World::~World() = default;
World::World(World&&) noexcept = default;
World& World::operator=(World&&) noexcept = default;

BodyId World::addSolid(const Solid& s, float friction) {
    PxRigidStatic* a = library().physics->createRigidStatic(poseOf(s.shape, s.pose));
    PxRigidActorExt::createExclusiveShape(*a, shapeOf(s.shape).any(), m->material(friction, 0.0f));
    return m->keep(a);
}

BodyId World::addGround(int wide, int deep, float cell, std::span<const float> heights, glm::vec3 corner, float friction) {
    if (wide < 2 || deep < 2 || heights.size() < size_t(wide) * size_t(deep)) return 0;
    std::vector<PxHeightFieldSample> samples(size_t(wide) * size_t(deep));  // (PhysX's rows run along x)
    for (int x = 0; x < wide; ++x)
        for (int z = 0; z < deep; ++z) {
            PxHeightFieldSample& s = samples[size_t(x) * size_t(deep) + size_t(z)];
            s.height = PxI16(std::lround(std::clamp((heights[size_t(z) * size_t(wide) + size_t(x)] - corner.y) * 256.0f, -32000.0f, 32000.0f)));
            s.materialIndex0 = s.materialIndex1 = 0;
        }
    PxHeightFieldDesc d;
    d.nbRows = PxU32(wide), d.nbColumns = PxU32(deep);
    d.samples.data = samples.data(), d.samples.stride = sizeof(PxHeightFieldSample);
    PxHeightField* field = PxCreateHeightField(d, library().physics->getPhysicsInsertionCallback());
    if (!field) return 0;
    m->grounds.push_back(field);
    PxRigidStatic* a = library().physics->createRigidStatic(PxTransform(px(corner)));
    PxRigidActorExt::createExclusiveShape(*a, PxHeightFieldGeometry(field, PxMeshGeometryFlags(), 1.0f / 256.0f, cell, cell), m->material(friction, 0.0f));
    return m->keep(a);
}

BodyId World::add(const BodyDesc& b) {
    PxRigidDynamic* a = library().physics->createRigidDynamic(poseOf(b.shape, b.pose));
    PxRigidActorExt::createExclusiveShape(*a, shapeOf(b.shape).any(), m->material(b.friction, b.bounce));
    PxRigidBodyExt::updateMassAndInertia(*a, std::max(b.density, 1e-3f));
    a->setLinearDamping(b.drag), a->setAngularDamping(b.spinDrag);
    a->setLinearVelocity(px(b.velocity)), a->setAngularVelocity(px(b.spin));
    a->setRigidBodyFlag(PxRigidBodyFlag::eENABLE_CCD, true);  // (small and quick: they'd go through the ground)
    a->setSolverIterationCounts(8, 2);
    a->setMaxDepenetrationVelocity(3.0f);  // (two put in the same spot part gently)
    ++m->moving;
    return m->keep(a);
}

void World::remove(BodyId id) {
    const auto it = m->all.find(id);
    if (it == m->all.end()) return;
    if (it->second->is<PxRigidDynamic>()) --m->moving;
    it->second->release();
    m->all.erase(it);
}
bool World::has(BodyId id) const { return m->all.count(id) != 0; }
int World::bodies() const { return m->moving; }
bool World::asleep(BodyId id) const {
    const PxRigidDynamic* a = m->mover(id);
    return !a || a->isSleeping();
}
Pose World::pose(BodyId id) const {
    const PxRigidActor* a = m->find(id);
    if (!a) return {};
    const PxTransform t = a->getGlobalPose();
    PxShape* s = nullptr;
    a->getShapes(&s, 1);
    const PxQuat q = s && s->getGeometry().getType() == PxGeometryType::eCAPSULE ? t.q * kUpright.getConjugate() : t.q;
    return {from(t.p), {q.w, q.x, q.y, q.z}};
}
glm::vec3 World::velocity(BodyId id) const {
    const PxRigidDynamic* a = m->mover(id);
    return a ? from(a->getLinearVelocity()) : glm::vec3(0.0f);
}
void World::push(BodyId id, glm::vec3 velocity, glm::vec3 spin) {
    PxRigidDynamic* a = m->mover(id);
    if (!a) return;
    a->setLinearVelocity(a->getLinearVelocity() + px(velocity));
    a->setAngularVelocity(a->getAngularVelocity() + px(spin));
}
void World::blast(glm::vec3 at, float radius, float speed) {
    for (auto& [id, actor] : m->all) {
        if (!actor->is<PxRigidDynamic>()) continue;
        const glm::vec3 d = from(actor->getGlobalPose().p) - at;
        const float far = glm::length(d);
        if (far >= radius) continue;
        const glm::vec3 way = far > 1e-3f ? d / far : glm::vec3(0, 1, 0);
        const float k = speed * (1.0f - far / radius);
        push(id, (way + glm::vec3(0.0f, 0.5f, 0.0f)) * k, glm::vec3(way.z, 0.0f, -way.x) * k * 2.0f);
    }
}
void World::step(float seconds) {
    m->scene->simulate(seconds);
    m->scene->fetchResults(true);
}

}  // namespace eng::physics
