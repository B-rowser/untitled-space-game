#include "usg/physics_world.h"

#include <cstring>

namespace usg {

// Box3D keeps masses in floats and inverts the inertia tensor through its determinant. A cruiser
// (6500 t, 1 km) or capital ship (500,000 t, 4 km) has a determinant past FLT_MAX, which Box3D
// silently turns into a zero inverse: the ship could never rotate. So every mass inside Box3D is
// this share of the real one, and forces and torques are scaled to match. Motion is unchanged;
// mass(), the masses and the forces the rest of the game sees are real kilograms and newtons.
static constexpr float kMassScale = 1e-7f;

void ConfigurePhysics(const PhysicsGlobals& globals) {
	b3SetLengthUnitsPerMeter(globals.lengthUnitsPerMeter);
}

PhysicsWorld::PhysicsWorld(const WorldSettings& settings) : settings_(settings) {
	b3WorldDef def = b3DefaultWorldDef();
	def.gravity = b3Vec3{0.0f, 0.0f, 0.0f};  // space: no up axis, no gravity
	def.workerCount = static_cast<uint32_t>(settings.workerCount < 1 ? 1 : settings.workerCount);
	def.enableSleep = settings.enableSleep;
	// Newtonian flight: ships reach many km/s. Box3D's default cap (400 m/s) would quietly bleed
	// momentum; the game's own sanity limit is Battle::kMaxSpeed.
	def.maximumLinearSpeed = 40000.0f * b3GetLengthUnitsPerMeter();
	world_ = b3CreateWorld(&def);
}

PhysicsWorld::~PhysicsWorld() {
	if (B3_IS_NON_NULL(world_)) {
		b3DestroyWorld(world_);
	}
}

b3Pos PhysicsWorld::toLocal(const Vec3& g) const {
	// b3Pos is float in the default build and double with BOX3D_DOUBLE_PRECISION.
	using Scalar = decltype(b3Pos{}.x);
	b3Pos p;
	p.x = static_cast<Scalar>(g.x - settings_.origin.x);
	p.y = static_cast<Scalar>(g.y - settings_.origin.y);
	p.z = static_cast<Scalar>(g.z - settings_.origin.z);
	return p;
}

Vec3 PhysicsWorld::toGlobal(b3Pos p) const {
	return Vec3{settings_.origin.x + p.x, settings_.origin.y + p.y, settings_.origin.z + p.z};
}

static b3BodyDef MakeBodyDef(const BodyState& state, b3Pos local, float linearDamping, float angularDamping) {
	b3BodyDef bd = b3DefaultBodyDef();
	bd.type = b3_dynamicBody;
	bd.position = local;
	bd.rotation = state.rotation;
	bd.linearVelocity = state.linearVelocity;
	bd.angularVelocity = state.angularVelocity;
	bd.linearDamping = linearDamping;
	bd.angularDamping = angularDamping;
	return bd;
}

BodyHandle PhysicsWorld::createCompound(const BodyState& state, const std::vector<BoxPart>& parts, float linearDamping,
										float angularDamping, bool contactEvents) {
	b3BodyDef bd = MakeBodyDef(state, toLocal(state.globalPosition), linearDamping, angularDamping);
	b3BodyId body = b3CreateBody(world_, &bd);
	for (const BoxPart& part : parts) {
		b3BoxHull box = b3MakeOffsetBoxHull(part.halfExtents.x, part.halfExtents.y, part.halfExtents.z, part.offset);
		b3ShapeDef sd = b3DefaultShapeDef();
		sd.density = part.density * kMassScale;
		sd.enableContactEvents = contactEvents;
		sd.enableHitEvents = contactEvents;
		b3CreateHullShape(body, &sd, &box.base);
	}
	track(body);
	return BodyHandle{body};
}

BodyHandle PhysicsWorld::createStaticSphere(const Vec3& center, float radius) {
	b3BodyDef bd = b3DefaultBodyDef();
	bd.type = b3_staticBody;
	bd.position = toLocal(center);
	b3BodyId body = b3CreateBody(world_, &bd);
	b3ShapeDef sd = b3DefaultShapeDef();
	sd.enableContactEvents = true;
	sd.enableHitEvents = true;
	b3Sphere sphere{b3Vec3{0, 0, 0}, radius};
	b3CreateSphereShape(body, &sd, &sphere);
	track(body);
	return BodyHandle{body};
}

BodyHandle PhysicsWorld::createHull(const BodyState& state, const b3HullData* hull, float density, float linearDamping) {
	b3BodyDef bd = MakeBodyDef(state, toLocal(state.globalPosition), linearDamping, 0.05f);
	b3BodyId body = b3CreateBody(world_, &bd);
	b3ShapeDef sd = b3DefaultShapeDef();
	sd.density = density * kMassScale;
	sd.enableContactEvents = false;
	b3CreateHullShape(body, &sd, hull);
	track(body);
	return BodyHandle{body};
}

BodyHandle PhysicsWorld::createHullAtCenter(const BodyState& cs, const b3HullData* hull, float density) {
	b3Vec3 lc = b3ComputeHullMass(hull, density).center;
	b3Vec3 offset = b3RotateVector(cs.rotation, lc);
	BodyState origin = cs;
	origin.globalPosition = {cs.globalPosition.x - offset.x, cs.globalPosition.y - offset.y, cs.globalPosition.z - offset.z};
	BodyHandle h = createHull(origin, hull, density, 0.0f);
	b3Body_SetLinearVelocity(h.id, cs.linearVelocity);  // body state velocity is the centre's
	return h;
}

void PhysicsWorld::track(b3BodyId body) {
	slot_[b3StoreBodyId(body)] = bodies_.size();
	bodies_.push_back(body);
}

// Debris wakes and sleeps all the time, creating and destroying bodies. Finding the body by a
// linear scan of every body ever made made long battles slower and slower; the slot map makes it
// constant time, and compacting keeps the list (and the state hash's walk) to live bodies. The
// order of the live bodies, which the state hash depends on, is unchanged.
void PhysicsWorld::destroy(BodyHandle body) {
	if (!body.valid()) {
		return;
	}
	auto it = slot_.find(b3StoreBodyId(body.id));
	if (it != slot_.end()) {
		bodies_[it->second] = b3_nullBodyId;
		slot_.erase(it);
		++dead_;
	}
	b3DestroyBody(body.id);
	if (dead_ > 1024 && dead_ * 2 > bodies_.size()) {
		size_t k = 0;
		for (b3BodyId id : bodies_) {
			if (B3_IS_NULL(id)) {
				continue;
			}
			bodies_[k] = id;
			slot_[b3StoreBodyId(id)] = k;
			++k;
		}
		bodies_.resize(k);
		dead_ = 0;
	}
}

BodyState PhysicsWorld::state(BodyHandle body) const {
	BodyState s;
	s.globalPosition = toGlobal(b3Body_GetPosition(body.id));
	s.rotation = b3Body_GetRotation(body.id);
	s.linearVelocity = b3Body_GetLinearVelocity(body.id);
	s.angularVelocity = b3Body_GetAngularVelocity(body.id);
	return s;
}

BodyState PhysicsWorld::centerState(BodyHandle body) const {
	BodyState s = state(body);
	s.globalPosition = toGlobal(b3Body_GetWorldCenterOfMass(body.id));
	return s;
}

float PhysicsWorld::mass(BodyHandle body) const {
	return b3Body_GetMass(body.id) / kMassScale;
}

b3Vec3 PhysicsWorld::rotationalInertiaDiagonal(BodyHandle body) const {
	b3MassData md = b3Body_GetMassData(body.id);
	return b3MulSV(1.0f / kMassScale, b3Vec3{md.inertia.cx.x, md.inertia.cy.y, md.inertia.cz.z});
}

void PhysicsWorld::setMassData(BodyHandle body, float mass, b3Vec3 center, const b3Matrix3& inertia) {
	b3MassData md{};
	md.mass = mass * kMassScale;
	md.center = center;
	md.inertia = b3MulSM(kMassScale, inertia);
	b3Body_SetMassData(body.id, md);
}

void PhysicsWorld::setPose(BodyHandle body, const Vec3& position, b3Quat rotation, b3Vec3 linearVelocity) {
	b3Body_SetTransform(body.id, toLocal(position), rotation);
	b3Body_SetLinearVelocity(body.id, linearVelocity);
	b3Body_SetAngularVelocity(body.id, b3Vec3{0, 0, 0});
}

void PhysicsWorld::setEnabled(BodyHandle body, bool enabled) {
	if (enabled) b3Body_Enable(body.id);
	else b3Body_Disable(body.id);
}

void PhysicsWorld::applyForce(BodyHandle body, b3Vec3 force) {
	b3Body_ApplyForceToCenter(body.id, b3MulSV(kMassScale, force), true);
}

void PhysicsWorld::applyTorque(BodyHandle body, b3Vec3 torque) {
	b3Body_ApplyTorque(body.id, b3MulSV(kMassScale, torque), true);
}

void PhysicsWorld::step(float dt, int subSteps) {
	b3World_Step(world_, dt, subSteps);
}

int PhysicsWorld::awakeBodyCount() const {
	return b3World_GetAwakeBodyCount(world_);
}

int PhysicsWorld::bodyCount() const {
	return b3World_GetCounters(world_).bodyCount;
}

int PhysicsWorld::contactCount() const {
	return b3World_GetCounters(world_).contactCount;
}

int PhysicsWorld::hitEventCount() const {
	return b3World_GetContactEvents(world_).hitCount;
}

void PhysicsWorld::hitPoints(float minSpeed, std::vector<Vec3>& out) const {
	b3ContactEvents ev = b3World_GetContactEvents(world_);
	for (int i = 0; i < ev.hitCount; ++i) {
		if (ev.hitEvents[i].approachSpeed >= minSpeed) {
			out.push_back(toGlobal(ev.hitEvents[i].point));
		}
	}
}

void PhysicsWorld::hits(float minSpeed, std::vector<Hit>& out) const {
	b3ContactEvents ev = b3World_GetContactEvents(world_);
	for (int i = 0; i < ev.hitCount; ++i) {
		const b3ContactHitEvent& e = ev.hitEvents[i];
		if (e.approachSpeed < minSpeed) continue;
		if (!b3Shape_IsValid(e.shapeIdA) || !b3Shape_IsValid(e.shapeIdB)) continue;
		out.push_back(Hit{BodyHandle{b3Shape_GetBody(e.shapeIdA)}, BodyHandle{b3Shape_GetBody(e.shapeIdB)}, toGlobal(e.point), e.normal,
						  e.approachSpeed});
	}
}

namespace {
struct Fnv {
	uint64_t h = 1469598103934665603ull;
	void add(const void* data, size_t n) {
		const auto* p = static_cast<const unsigned char*>(data);
		for (size_t i = 0; i < n; ++i) {
			h ^= p[i];
			h *= 1099511628211ull;
		}
	}
	void addFloat(float f) {
		uint32_t bits;
		std::memcpy(&bits, &f, sizeof bits);
		add(&bits, sizeof bits);
	}
	void addVec(b3Vec3 v) {
		addFloat(v.x);
		addFloat(v.y);
		addFloat(v.z);
	}
};
}  // namespace

uint64_t PhysicsWorld::stateHash() const {
	Fnv f;
	for (b3BodyId id : bodies_) {
		if (B3_IS_NULL(id)) {
			continue;
		}
		b3Pos p = b3Body_GetPosition(id);
		b3Quat q = b3Body_GetRotation(id);
		f.add(&p, sizeof p);
		f.addVec(q.v);
		f.addFloat(q.s);
		f.addVec(b3Body_GetLinearVelocity(id));
		f.addVec(b3Body_GetAngularVelocity(id));
	}
	return f.h;
}

}  // namespace usg
