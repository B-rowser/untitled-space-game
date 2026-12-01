// Path planning around asteroids. Space is mostly empty, so a straight line is tried first; only
// when it is blocked does the planner run A* over a coarse 3D grid around the asteroids, then
// pull the path tight (keep only the waypoints needed to see the next one).
#pragma once

#include <vector>

#include "usg/map_def.h"

namespace usg {

class Navigator {
public:
	void setObstacles(std::vector<AsteroidDef> obstacles);
	const std::vector<AsteroidDef>& obstacles() const { return obs_; }

	// Waypoints from `a` to `b` for a ship that needs `clearance` metres from any rock. The last
	// waypoint is `b` (moved out of a rock if it was inside one). Empty if no path was found.
	std::vector<Vec3> plan(const Vec3& a, const Vec3& b, double clearance) const;
	// Does the segment stay `clearance` away from every rock?
	bool clear(const Vec3& a, const Vec3& b, double clearance) const;
	// `p` pushed out of any rock it is inside (with clearance).
	Vec3 outside(const Vec3& p, double clearance) const;

	static constexpr int kMaxCells = 72;  // per axis

private:
	std::vector<AsteroidDef> obs_;
};

}  // namespace usg
