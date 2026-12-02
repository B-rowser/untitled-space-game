// Sensors v1: visual and thermal detection, line-of-sight occlusion, tracks per side.
//
// Each sensor module's `range` is how far it sees a frigate-sized hull (250 m) by eye. Visual
// range scales with the square root of the target's length. Thermal range is 1.5 times that for
// a frigate at full burn and scales with the square root of the target's heat: reactors leak a
// little heat, main engines a lot while they burn. A ship running cold throttles its reactors and
// shuts its engines and guns, so only something close can see it.
//
// Ships within link reach of each other form proximity groups (battle_uplink.cpp) that pool what
// they see. The group linked to the mothership is the side's picture (and the player's); a group
// cut off from it keeps its own. A track that is not
// refreshed is kept for kTrackMemory seconds as a dead-reckoned guess, then dropped. Scripts see
// tracks; guns only fire at fresh ones.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

namespace {
constexpr double kVisualRefLength = 250.0;  // m, a frigate
constexpr double kThermalRefHeat = 2.2e10;  // W, a frigate at full burn
constexpr double kThermalRangeFactor = 1.5;
constexpr double kReactorLeak = 0.1;        // share of reactor output that shows as heat
constexpr double kEngineHeat = 3.0;         // heat per watt fed to burning engines
constexpr double kRcsHeat = 0.15;           // thrusters in full use, as a share of the main engines' burn heat
}  // namespace

void Battle::placeShip(int ship, const Vec3& position, b3Quat rotation, b3Vec3 velocity) {
	if (ship < 0 || ship >= (int)ships_.size() || ships_[ship].broken) return;
	world_->setPose(ships_[ship].body, position, rotation, velocity);
}

void Battle::setRunCold(int ship, bool cold) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	Ship& s = ships_[ship];
	if (s.sys.cold == cold) return;
	s.sys.cold = cold;
	s.sys.Update(hulls_[s.hull]);
}

float Battle::shipHeat(int ship) const {
	const Ship& s = ships_[ship];
	if (s.wrecked) return 0;
	double burn = kReactorLeak * s.sys.powerOutput + kEngineHeat * s.sys.enginePower;  // full burn
	// Thrusters (turning, side and reverse pushes) glow too, a little: every manoeuvre is a burn.
	double rcs = kRcsHeat * kEngineHeat * s.sys.enginePower * s.rcs;
	// The cruise drive: hot while spooled or coasting on it, a beacon while the torch burns.
	if (s.cruise == Cruise::Cruising) return (float)(std::max(3.0, kCruiseHeat * s.throttle) * burn + rcs);
	if (s.cruise == Cruise::Spooling) return (float)(3.0 * burn + rcs);
	return (float)(kReactorLeak * s.sys.powerOutput + kEngineHeat * s.sys.enginePower * s.throttle + rcs);
}

bool Battle::occluded(const Vec3& a, const Vec3& b) const {
	double d[3] = {b.x - a.x, b.y - a.y, b.z - a.z};
	double len2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
	if (len2 <= 0) return false;
	for (const Occluder& o : occluders_) {
		double m[3] = {o.center.x - a.x, o.center.y - a.y, o.center.z - a.z};
		double t = std::clamp((m[0] * d[0] + m[1] * d[1] + m[2] * d[2]) / len2, 0.0, 1.0);
		double e[3] = {m[0] - t * d[0], m[1] - t * d[1], m[2] - t * d[2]};
		if (e[0] * e[0] + e[1] * e[1] + e[2] * e[2] < o.radius * o.radius) return true;
	}
	return false;
}

namespace {
// Refresh one track from this pass's detection (`bands` 0: not seen).
void Refresh(Track& t, uint8_t bands, double now, const BodyState& c) {
	if (bands) {
		t.known = true;
		t.fresh = true;
		t.bands = bands;
		t.seen = now;
		t.pos = c.globalPosition;
		t.vel = c.linearVelocity;
	} else {
		t.fresh = false;
		t.bands = 0;
		if (t.known && now - t.seen > Battle::kTrackMemory) t = Track{};
	}
}
}  // namespace

void Battle::sense() {
	const int n = (int)ships_.size();
	const double now = time();
	std::vector<BodyState> center(n);
	std::vector<char> alive(n);
	std::vector<double> heat(n);
	for (int i = 0; i < n; ++i) {
		alive[i] = !ships_[i].wrecked && !ships_[i].sys.destroyed;
		if (!ships_[i].wrecked) center[i] = world_->centerState(ships_[i].body);
		heat[i] = shipHeat(i);
	}
	// What each ship's own sensors pick up: det[i * n + j] is the bands ship i sees ship j in.
	std::vector<uint8_t>& det = ownDetect_;
	det.assign((size_t)n * n, 0);
	for (int j = 0; j < n; ++j) {
		if (ships_[j].wrecked) continue;
		const Vec3& pj = center[j].globalPosition;
		double visScale = std::sqrt(hulls_[ships_[j].hull].length / kVisualRefLength);
		double thermScale = kThermalRangeFactor * std::sqrt(heat[j] / kThermalRefHeat);
		for (int i = 0; i < n; ++i) {
			if (!alive[i] || ships_[i].side == ships_[j].side || ships_[i].sys.sensorRange <= 0) continue;
			const Vec3& pi = center[i].globalPosition;
			double dx = pj.x - pi.x, dy = pj.y - pi.y, dz = pj.z - pi.z;
			double d = std::sqrt(dx * dx + dy * dy + dz * dz);
			double r = ships_[i].sys.sensorRange;
			double fv = 1, ft = 1;
			if (!nebulae_.empty() && d <= r * std::max(visScale, thermScale)) nebulaFactor(pi, pj, fv, ft);
			uint8_t could = (d <= r * visScale * fv ? 1 : 0) | (d <= r * thermScale * ft ? 2 : 0);
			if (could && !occluded(pi, pj)) det[(size_t)i * n + j] = could;
		}
	}
	updateUplink(center, alive);

	// The side's picture: everything its linked ships see (fleet sensor sharing over the uplink).
	for (int side = 0; side < 2; ++side) {
		std::vector<Track>& tr = tracks_[side];
		tr.resize(n);
		for (int j = 0; j < n; ++j) {
			if (ships_[j].side == side || ships_[j].wrecked) {
				tr[j] = Track{};
				continue;
			}
			uint8_t bands = 0;
			for (int i = 0; i < n && bands != 3; ++i)
				if (ships_[i].side == side && linked_[i]) bands |= det[(size_t)i * n + j];
			Refresh(tr[j], bands, now, center[j]);
		}
	}
	// What each proximity group sees between its members.
	std::vector<uint8_t> groupDet((size_t)n * n, 0);
	auto groupOf = [&](int i) { return i < (int)group_.size() ? group_[i] : -1; };
	for (int i = 0; i < n; ++i)
		if (groupOf(i) >= 0)
			for (int j = 0; j < n; ++j) groupDet[(size_t)groupOf(i) * n + j] |= det[(size_t)i * n + j];
	localTracks_.resize(n);
	for (int i = 0; i < n; ++i) {
		std::vector<Track>& tr = localTracks_[i];
		tr.resize(n);
		for (int j = 0; j < n; ++j) {
			if (!alive[i] || ships_[j].side == ships_[i].side || ships_[j].wrecked) {
				tr[j] = Track{};
				continue;
			}
			if (linked_[i]) tr[j] = tracks_[ships_[i].side][j];  // cut off later, it remembers the fleet's picture
			else Refresh(tr[j], groupOf(i) >= 0 ? groupDet[(size_t)groupOf(i) * n + j] : det[(size_t)i * n + j], now, center[j]);
		}
	}
}

double Battle::visualReach(int ship, int hull) const {
	if (ship < 0 || ship >= (int)ships_.size() || hull < 0 || hull >= (int)hulls_.size()) return 0;
	return ships_[ship].sys.sensorRange * std::sqrt(hulls_[hull].length / kVisualRefLength);
}

double Battle::thermalReach(int ship, double heat) const {
	if (ship < 0 || ship >= (int)ships_.size()) return 0;
	return ships_[ship].sys.sensorRange * kThermalRangeFactor * std::sqrt(std::max(0.0, heat) / kThermalRefHeat);
}

}  // namespace usg
