// Battle: one running simulation, the thing the Godot front end (and headless tests) drive.
//
// Owns the Box3D region world, the ships (designs, live systems and autopilots), and the debris
// catalogue that wakes debris near ships. Everything here is deterministic: the same orders on
// the same ticks give the same state on every machine running the same build.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "usg/debris_catalogue.h"
#include "usg/physics_world.h"
#include "usg/ship_design.h"
#include "usg/ship_systems.h"

namespace usg {

struct ShipView {  // what the front end needs each tick
	Vec3 position;   // hull origin, global metres
	b3Quat rotation;
	b3Vec3 velocity;
};

struct FireResult {
	int ship = -1;  // -1: the shot hit nothing
	HitReport hit;
};

class Battle {
public:
	static constexpr float kDt = 1.0f / 30.0f;
	static constexpr int kSubSteps = 4;

	struct Settings {
		int workers = 4;
		uint64_t seed = 42;
		int shipsPerSide = 40;
		int debrisPieces = 200000;
		double debrisFieldHalf = 12000.0;  // m
	};

	// `hulls` are the available designs, smallest first. Each side gets a mix, mostly small craft.
	Battle(const Settings& settings, std::vector<HullDef> hulls);
	~Battle();

	// Advance one fixed 30 Hz tick.
	void step();

	uint64_t tick() const { return tick_; }
	double time() const { return tick_ * (double)kDt; }

	const std::vector<HullDef>& hulls() const { return hulls_; }
	int shipCount() const { return (int)ships_.size(); }
	int shipHull(int ship) const { return ships_[ship].hull; }
	int shipSide(int ship) const { return ships_[ship].side; }
	ShipView shipView(int ship) const;
	const ShipSystems& shipSystems(int ship) const { return ships_[ship].sys; }

	// Orders (the RTS layer and, later, scripts issue these).
	void orderMove(int ship, const Vec3& target);
	void orderStop(int ship);

	// Test shot: a ray from `origin` along unit `dir`; damages the first ship it reaches.
	// Weapons (M1 step 3) will go through the same hit path.
	FireResult fire(const Vec3& origin, b3Vec3 dir, const Shot& shot);

	// Debris for drawing: awake pieces, plus cold pieces whose path is inside the box now.
	void debrisNear(const AABB& box, std::vector<Vec3>& positions, std::vector<float>& radii);

	const DebrisCatalogue& debris() const { return *debris_; }
	double lastStepMs() const { return lastStepMs_; }
	uint64_t stateHash() const;

private:
	struct Ship {
		BodyHandle body;
		int hull;
		int side;
		bool hasTarget;
		Vec3 target;
		ShipSystems sys;
	};
	void steer(Ship& s);
	void activateDebris();

	Settings settings_;
	std::vector<HullDef> hulls_;
	std::vector<Ship> ships_;
	std::vector<b3HullData*> debrisShapes_;
	std::unique_ptr<PhysicsWorld> world_;
	std::unique_ptr<DebrisCatalogue> debris_;
	uint64_t tick_ = 0;
	double lastStepMs_ = 0;
	std::vector<uint32_t> scratch_;
};

}  // namespace usg
