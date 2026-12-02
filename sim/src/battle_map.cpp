// The map in the battle: asteroids (solid, block sensors, planned around), nebulae (shorten
// sensor ranges), and ship courses planned around the asteroids.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

namespace {
// Length of segment a-b inside the sphere (c, r).
double InsideLength(const Vec3& a, const Vec3& b, const Vec3& c, double r) {
	double d[3] = {b.x - a.x, b.y - a.y, b.z - a.z};
	double f[3] = {a.x - c.x, a.y - c.y, a.z - c.z};
	double A = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
	if (A <= 0) return 0;
	double B = 2 * (f[0] * d[0] + f[1] * d[1] + f[2] * d[2]);
	double C = f[0] * f[0] + f[1] * f[1] + f[2] * f[2] - r * r;
	double disc = B * B - 4 * A * C;
	if (disc <= 0) return 0;
	double s = std::sqrt(disc);
	double t0 = std::clamp((-B - s) / (2 * A), 0.0, 1.0), t1 = std::clamp((-B + s) / (2 * A), 0.0, 1.0);
	return (t1 - t0) * std::sqrt(A);
}
}  // namespace

void Battle::setupMap(const MapDef& map) {
	nav_.setObstacles(map.asteroids);
	nebulae_ = map.nebulae;
	relays_ = map.relays;
	relayHolder_.assign(relays_.size(), -1);
	for (const AsteroidDef& a : map.asteroids) reserve_.push_back({a.gas, a.metal});
	for (const AsteroidDef& a : map.asteroids) {
		asteroidBodies_.push_back(world_->createStaticSphere(a.center, (float)a.radius));
		occluders_.push_back(Occluder{a.center, a.radius});
	}
}

void Battle::nebulaFactor(const Vec3& a, const Vec3& b, double& visual, double& thermal) const {
	visual = thermal = 1.0;
	for (const NebulaDef& n : nebulae_) {
		double inside = InsideLength(a, b, n.center, n.radius);
		if (inside <= 0) continue;
		double depth = inside / n.radius;  // in radii of cloud
		visual *= std::pow((double)n.visual, depth);
		thermal *= std::pow((double)n.thermal, depth);
	}
}

double Battle::uplinkFactor(const Vec3& a, const Vec3& b) const {
	double f = 1.0;
	for (const NebulaDef& n : nebulae_) {
		if (n.uplink >= 1.0f) continue;
		double inside = InsideLength(a, b, n.center, n.radius);
		if (inside > 0) f *= std::pow((double)n.uplink, inside / n.radius);
	}
	return f;
}

int Battle::gasNebulaAt(const Vec3& p) const {
	for (int k = 0; k < (int)nebulae_.size(); ++k) {
		const NebulaDef& n = nebulae_[k];
		double dx = p.x - n.center.x, dy = p.y - n.center.y, dz = p.z - n.center.z;
		if (n.gas > 0 && dx * dx + dy * dy + dz * dz < n.radius * n.radius) return k;
	}
	return -1;
}

void Battle::setCourse(int i, const Vec3& target, float speed) {
	Ship& s = ships_[i];
	s.speedCap = std::max(0.0f, speed);
	Vec3 t = clampToMap(target);
	const HullDef& def = hulls_[s.hull];
	const double clearance = 0.6 * def.length + 300.0;
	// Same destination as the course already planned: keep it (scripts repeat their orders).
	if (s.hasTarget && !s.path.empty()) {
		double dx = s.target.x - t.x, dy = s.target.y - t.y, dz = s.target.z - t.z;
		if (dx * dx + dy * dy + dz * dz < 1.0) return;
	}
	s.hasTarget = true;
	if (s.wrecked) {
		s.target = t;
		s.path.assign(1, t);
		s.leg = 0;
		return;
	}
	Vec3 from = world_->centerState(s.body).globalPosition;
	s.path = nav_.plan(from, t, clearance);
	if (s.path.empty()) s.path.assign(1, nav_.outside(t, clearance));  // no way through: try straight
	s.target = s.path.back();
	s.leg = 0;
}

double Battle::pathLeft(const Ship& s, const Vec3& from) const {
	auto dist = [](const Vec3& a, const Vec3& b) {
		double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
		return std::sqrt(dx * dx + dy * dy + dz * dz);
	};
	if (s.path.empty()) return dist(from, s.target);
	double d = dist(from, s.path[s.leg]);
	for (size_t k = s.leg + 1; k < s.path.size(); ++k) d += dist(s.path[k - 1], s.path[k]);
	return d;
}

}  // namespace usg
