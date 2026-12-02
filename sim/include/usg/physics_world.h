// Thin adapter over one Box3D world.
//
// The rest of the sim core talks to physics only through this class, so Box3D's API lives in
// one place and version upgrades or local patches stay cheap. One PhysicsWorld is one "hot"
// map region: positions inside it are local to the region origin, which keeps coordinates
// small enough for single-precision Box3D.
#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "box3d/box3d.h"

namespace usg {

struct Vec3 {
	double x = 0, y = 0, z = 0;
};

// Process-wide physics settings. Box3D's length unit is global, so set it once, before any
// world is created.
struct PhysicsGlobals {
	// Scales Box3D's internal tolerances. Our coordinates are always metres; a value of 10
	// tells Box3D to treat 10 of our units as one of its "metres", which moves its tuned
	// 0.1-10 m object range to 1-100 m.
	float lengthUnitsPerMeter = 1.0f;
};
void ConfigurePhysics(const PhysicsGlobals& globals);

struct WorldSettings {
	Vec3 origin;          // region origin in global map coordinates (metres)
	int workerCount = 1;  // >1 uses Box3D's internal scheduler
	bool enableSleep = true;
};

// A box that is part of a body's compound shape, in body-local metres.
struct BoxPart {
	b3Vec3 halfExtents;
	b3Vec3 offset;
	float density;  // kg/m^3
};

struct BodyHandle {
	b3BodyId id = b3_nullBodyId;
	bool valid() const { return B3_IS_NON_NULL(id); }
};

struct BodyState {
	Vec3 globalPosition;
	b3Quat rotation;
	b3Vec3 linearVelocity;
	b3Vec3 angularVelocity;
};

class PhysicsWorld {
public:
	explicit PhysicsWorld(const WorldSettings& settings);
	~PhysicsWorld();
	PhysicsWorld(const PhysicsWorld&) = delete;
	PhysicsWorld& operator=(const PhysicsWorld&) = delete;

	const Vec3& origin() const { return settings_.origin; }

	// Bodies are created at their real position (Box3D's guidance: never create at the
	// origin and teleport). Positions are global; the adapter converts to region-local.
	BodyHandle createCompound(const BodyState& state, const std::vector<BoxPart>& parts, float linearDamping,
							  float angularDamping, bool contactEvents);
	BodyHandle createHull(const BodyState& state, const b3HullData* hull, float density, float linearDamping);
	// Same, but `state` describes the centre of mass: its position and its velocity. Use this
	// when restoring a body from stored state, because a body origin that is not the centre of
	// mass moves differently from the centre while the body spins.
	BodyHandle createHullAtCenter(const BodyState& centerState, const b3HullData* hull, float density);
	// A fixed sphere (an asteroid). Hit events on, so ships hitting it are reported.
	BodyHandle createStaticSphere(const Vec3& center, float radius);
	void destroy(BodyHandle body);

	BodyState state(BodyHandle body) const;  // origin position, centre-of-mass velocity
	// Teleport a body (scenario setup and tests): origin position, rotation, velocity; spin cleared.
	void setPose(BodyHandle body, const Vec3& position, b3Quat rotation, b3Vec3 linearVelocity);
	BodyState centerState(BodyHandle body) const;  // centre-of-mass position and velocity
	float mass(BodyHandle body) const;
	b3Vec3 rotationalInertiaDiagonal(BodyHandle body) const;
	// Override mass properties (ships compute theirs from modules). `center` is in body space;
	// `inertia` is about the centre of mass.
	void setMassData(BodyHandle body, float mass, b3Vec3 center, const b3Matrix3& inertia);
	// A disabled body is out of the simulation (no contacts, no motion) but keeps its pose.
	void setEnabled(BodyHandle body, bool enabled);
	void applyForce(BodyHandle body, b3Vec3 force);
	void applyTorque(BodyHandle body, b3Vec3 torque);

	void step(float dt, int subSteps);

	int awakeBodyCount() const;
	int bodyCount() const;
	int contactCount() const;
	int hitEventCount() const;  // hit events from the last step
	// Global positions of last step's hit events faster than minSpeed (m/s).
	void hitPoints(float minSpeed, std::vector<Vec3>& out) const;
	struct Hit {
		BodyHandle a, b;
		Vec3 point;       // global
		b3Vec3 normal;    // from a to b
		float speed;      // approach speed, m/s
	};
	// Hit events from the last step at or above `minSpeed`, in Box3D's (deterministic) order.
	void hits(float minSpeed, std::vector<Hit>& out) const;
	float bodyMass(BodyHandle body) const { return mass(body); }

	// FNV-1a over every body's transform and velocity in creation order. Two runs that
	// produce the same hash took bit-identical paths.
	uint64_t stateHash() const;

	b3WorldId raw() const { return world_; }

private:
	b3Pos toLocal(const Vec3& global) const;
	Vec3 toGlobal(b3Pos local) const;

	WorldSettings settings_;
	b3WorldId world_ = b3_nullWorldId;
	void track(b3BodyId body);
	std::vector<b3BodyId> bodies_;  // creation order, null when destroyed (compacted now and then)
	std::unordered_map<uint64_t, size_t> slot_;  // b3StoreBodyId -> index in bodies_
	size_t dead_ = 0;                            // null entries in bodies_
};

}  // namespace usg
