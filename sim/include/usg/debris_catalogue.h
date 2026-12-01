// Debris catalogue: every debris piece, kept forever, simulated only when something is near.
//
// In zero-g, a piece that nothing touches moves in a straight line at constant velocity, so a
// cold piece is a record (t0, x0, v, orientation, spin) and its position at any time is
// x0 + v * (t - t0). Box3D only holds a piece while it is "awake": woken when a ship's
// activation bubble will reach its path, written back to a fresh record when it is clear again.
//
// Finding which cold pieces a bubble will reach uses a uniform grid over each piece's swept path
// for a time window. The grid for the next window is built on a background thread from a
// snapshot, so the 30 Hz tick never pays for a rebuild. Pieces put to sleep after a snapshot sit
// in a small "dirty" list that is checked directly until the next grid includes them.
#pragma once

#include <cstdint>
#include <future>
#include <memory>
#include <vector>

#include "usg/physics_world.h"

namespace usg {

struct DebrisRecord {
	double t0;           // time this record is valid from (s)
	double x0[3];        // global centre-of-mass position at t0 (m), double so the map can be huge
	float v[3];          // centre-of-mass velocity (m/s)
	float q0[4];         // orientation at t0 (x, y, z, w)
	float w[3];          // angular velocity (rad/s), replayed as a constant spin while cold
	float radius;        // bounding radius (m)
	uint16_t shape;      // index into the catalogue's hull templates
	uint16_t flags;      // kAwake, kTouched
	uint32_t sourceShip; // ship this came from (for salvage and "find that reactor" missions)
	int32_t body;        // index into awake body slots, -1 when cold

	static constexpr uint16_t kAwake = 1;
	static constexpr uint16_t kTouched = 2;  // velocity changed by a collision at some point
};

struct AABB {
	double lo[3], hi[3];
};

struct CatalogueStats {
	long wakes = 0, sleeps = 0;
	int awake = 0;
	int indexBuilds = 0;
	double lastIndexBuildMs = 0;
	size_t indexEntries = 0;
	size_t dirty = 0;
};

class DebrisCatalogue {
public:
	struct Settings {
		double cellSize = 1000.0;  // m
		double window = 30.0;      // s covered by one grid
		double lookahead = 2.0;    // s of extra path so queries can look ahead
	};

	DebrisCatalogue(Settings settings, std::vector<b3HullData*> shapes, float density);
	~DebrisCatalogue();

	// Register another hull template (e.g. a wreck section) with its own density. Returns its
	// shape index. The catalogue does not take ownership.
	uint16_t addShape(b3HullData* hull, float density);

	uint32_t add(const DebrisRecord& r);
	size_t size() const { return records_.size(); }
	const DebrisRecord& record(uint32_t id) const { return records_[id]; }

	// Exact position of a cold piece (or last-written state of an awake one) at time t.
	Vec3 positionAt(uint32_t id, double t) const;
	// Orientation of a cold piece at time t (constant spin from its record).
	b3Quat orientationAt(uint32_t id, double t) const;

	// Call once per tick before queries. Swaps in a finished background grid and starts the
	// next build when due.
	void update(double now);
	// Build the first grid synchronously (at load).
	void buildInitialIndex(double now);

	// Cold pieces whose path between t0 and t1 passes through the box (exact segment test).
	void queryCold(const AABB& box, double t0, double t1, std::vector<uint32_t>& out);

	// Move a cold piece into Box3D at its exact state, or write an awake one back.
	void wake(uint32_t id, PhysicsWorld& world, double now);
	void sleep(uint32_t id, PhysicsWorld& world, double now);

	const std::vector<uint32_t>& awakeIds() const { return awake_; }
	BodyHandle bodyOf(uint32_t id) const { return bodies_[records_[id].body]; }

	CatalogueStats stats() const;
	uint64_t hash() const;  // FNV-1a over all records

	size_t memoryBytes() const;

private:
	struct Slim {  // what a grid build needs from a record
		double t0;
		double x0[3];
		float v[3];
		bool cold;
	};
	static Slim SlimOf(const DebrisRecord& r);
	static constexpr size_t kSnapshotTicks = 15;  // spread the snapshot copy over this many ticks

	struct Grid {
		double tStart = 0, tEnd = 0;   // time span covered
		double snapshotTime = 0;        // records as of this time
		size_t snapshotCount = 0;       // records that existed then
		std::vector<uint64_t> keys;     // sorted cell keys
		std::vector<uint32_t> ids;      // parallel to keys
	};
	static std::unique_ptr<Grid> BuildGrid(std::vector<Slim> snapshot, double tStart, double tEnd,
										   double snapshotTime, double cellSize);
	static bool SegmentHitsBox(const DebrisRecord& r, double t0, double t1, const AABB& box);

	Settings settings_;
	std::vector<b3HullData*> shapes_;
	std::vector<float> densities_;  // per shape
	std::vector<DebrisRecord> records_;
	std::vector<double> sleptAt_;        // time each piece last went cold (0 = never woken)
	std::vector<BodyHandle> bodies_;     // awake body slots
	std::vector<int32_t> freeSlots_;
	std::vector<uint32_t> awake_;
	std::vector<uint32_t> dirty_;        // slept after the active grid's snapshot
	std::vector<uint32_t> stamp_;        // query de-duplication
	uint32_t stampValue_ = 0;

	std::unique_ptr<Grid> grid_;
	std::future<std::unique_ptr<Grid>> pending_;
	bool snapshotting_ = false;
	size_t snapCursor_ = 0;
	size_t snapTarget_ = 0;
	double snapTime_ = 0;
	std::vector<Slim> snap_;
	CatalogueStats stats_;
};

}  // namespace usg
