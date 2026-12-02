// Sensors (docs/sensors.md): six bands, line-of-sight occlusion, emission control, jamming,
// and tracks with uncertainty per side.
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
// tracks; guns only fire at fresh ones, and aim where the track says the target is.
//
// Active bands: radar (EMCON 0) finds hulls by size and radar cross-section, and is heard on EM
// at twice its range. Lidar paints the gun target precisely (a laser's lock), and the target hears
// it. Passive bands besides eye and heat: EM hears radar, jammers and uplink chatter, giving a
// rough bearing; grav (every kGravEvery s) feels mass times acceleration through rock and cloud.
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
// Emissions, as the range a reference passive sensor (kEMRefSensor) hears them at.
constexpr double kEMRefSensor = 40000.0;    // m, a frigate's passive sensor
constexpr double kRadarHeard = 2.0;         // radar: times its own range
constexpr double kUplinkChatter = 0.1;      // uplink traffic: times the uplink range
constexpr double kJammerHeard = 3.0;        // jammer: times its own range
// Jamming: what is left of radar, lidar and uplink reach near an active jammer.
constexpr double kJamRadar = 0.35, kJamLidar = 0.6, kJamUplink = 0.25;
// Grav: signal is mass times (acceleration + a floor for station-keeping and reactors).
constexpr double kGravFloor = 0.5;          // m/s²
// Track error, m per m of distance, by band; the best band sets the track's error.
constexpr double kErrVisual = 0.0005, kErrThermal = 0.003, kErrRadar = 0.002, kErrLidar = 0.0002, kErrEM = 0.08, kErrGrav = 0.05;
constexpr double kErrGravFloor = 1000.0;
constexpr double kErrEpoch = 4.0;           // s an error offset holds before it wanders
constexpr uint8_t kClassBands = kSenseVisual | kSenseRadar | kSenseLidar;

uint64_t Mix(uint64_t x) {
	x += 0x9e3779b97f4a7c15ull;
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
	x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
	return x ^ (x >> 31);
}
// Where side `side` places ship `j` off its true position: a direction that holds for a few
// seconds, scaled by the track's error. Deterministic.
Vec3 Offset(int side, int j, double now, double error) {
	if (error <= 0) return Vec3{0, 0, 0};
	uint64_t h = Mix((uint64_t)side * 0x100000001b3ull ^ (uint64_t)j * 0x9e37ull ^ (uint64_t)(now / kErrEpoch) * 0x51ed27ull);
	double u = (h & 0xffff) / 65535.0, v = ((h >> 16) & 0xffff) / 65535.0, w = ((h >> 32) & 0xffff) / 65535.0;
	double z = 2 * u - 1, a = 2 * B3_PI * v, r = std::sqrt(std::max(0.0, 1 - z * z)), k = error * (0.3 + 0.7 * w);
	return Vec3{k * r * std::cos(a), k * r * std::sin(a), k * z};
}
}  // namespace

void Battle::setEmcon(int ship, int level) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	ships_[ship].emcon = std::clamp(level, 0, 3);
}

void Battle::setJamming(int ship, bool on) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	ships_[ship].jamming = on;
}

float Battle::shipEmission(int ship) const {
	const Ship& s = ships_[ship];
	if (s.wrecked || s.sys.destroyed) return 0;
	double e = 0;
	if (s.emcon == 0 && s.sys.radarRange > 0) e = std::max(e, kRadarHeard * s.sys.radarRange);
	if (s.emcon < 2 && s.sys.uplinkRange > 0) e = std::max(e, kUplinkChatter * s.sys.uplinkRange);
	if (shipJamming(ship)) e = std::max(e, kJammerHeard * s.sys.jamRange);
	return (float)e;
}

double Battle::shipGravSignal(int ship) const {
	const Ship& s = ships_[ship];
	if (s.wrecked) return 0;
	double a = s.accelNow;  // what its own burns are doing to it now (Newtonian flight, the torch included)
	return s.mass * (a + kGravFloor);
}

Battle::Signature Battle::signature(int ship) const {
	Signature g;
	if (ship < 0 || ship >= (int)ships_.size() || ships_[ship].wrecked) return g;
	const HullDef& h = hulls_[ships_[ship].hull];
	const double size = std::sqrt(h.length / kVisualRefLength);
	const bool screened = ship < (int)jamCover_.size() && jamCover_[ship];
	g.visual = kRefPassive * size;
	g.thermal = kRefPassive * kThermalRangeFactor * std::sqrt(std::max(0.0, (double)shipHeat(ship)) / kThermalRefHeat);
	g.radar = kRefRadar * size * std::sqrt(std::sqrt(h.radarCrossSection)) * (screened ? kJamRadar : 1.0);
	g.em = shipEmission(ship);
	double gravRef = 1e9;
	for (const HullDef& d : hulls_)
		if (d.role == "frigate") gravRef = d.mass * (d.accel + kGravFloor);
	g.grav = kRefGrav * std::sqrt(shipGravSignal(ship) / gravRef);
	return g;
}

double Battle::linkScale(int u, int v, const Vec3& pu, const Vec3& pv) const {
	double k = nebulae_.empty() ? 1.0 : uplinkFactor(pu, pv);  // dense clouds cut the link
	auto hit = [&](int i) { return i >= 0 && i < (int)jamHit_.size() && jamHit_[i]; };
	if (hit(u) || hit(v)) k *= kJamUplink;
	return k;
}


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
void Refresh(Track& t, uint8_t bands, float error, double now, const BodyState& c, int side, int j) {
	if (bands) {
		t.known = true;
		t.fresh = true;
		t.bands = bands;
		t.seen = now;
		t.error = error;
		t.classKnown = (bands & kClassBands) != 0;
		Vec3 o = Offset(side, j, now, error);
		t.pos = Vec3{c.globalPosition.x + o.x, c.globalPosition.y + o.y, c.globalPosition.z + o.z};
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
	const size_t nn = (size_t)n * n;
	std::vector<BodyState> center(n);
	std::vector<char> alive(n);
	std::vector<double> heat(n), emission(n), grav(n);
	for (int i = 0; i < n; ++i) {
		alive[i] = !ships_[i].wrecked && !ships_[i].sys.destroyed;
		if (!ships_[i].wrecked) center[i] = world_->centerState(ships_[i].body);
		heat[i] = shipHeat(i);
		emission[i] = shipEmission(i);
		grav[i] = shipGravSignal(i);
	}
	auto dist = [&](int a, int b) {
		const Vec3 &pa = center[a].globalPosition, &pb = center[b].globalPosition;
		double dx = pb.x - pa.x, dy = pb.y - pa.y, dz = pb.z - pa.z;
		return std::sqrt(dx * dx + dy * dy + dz * dz);
	};
	// Jamming: who sits inside an active jammer's bubble, friendly (screened) or enemy (hit).
	jamHit_.assign(n, 0);
	jamCover_.assign(n, 0);
	for (int k = 0; k < n; ++k) {
		if (!alive[k] || !shipJamming(k)) continue;
		for (int i = 0; i < n; ++i)
			if (alive[i] && dist(k, i) <= ships_[k].sys.jamRange) (ships_[i].side == ships_[k].side ? jamCover_ : jamHit_)[i] = 1;
	}
	// The reference for grav: a frigate at full burn (else 1 GN).
	double gravRef = 1e9;
	for (const HullDef& h : hulls_)
		if (h.role == "frigate") gravRef = h.mass * (h.accel + kGravFloor);
	const bool gravPass = now >= nextGrav_;
	if (gravPass) nextGrav_ = now + kGravEvery;
	if (gravDetect_.size() != nn) gravDetect_.assign(nn, 0), gravError_.assign(nn, 0.0f);

	classifyActivity(center, alive);
	++sensePasses_;
	// What each ship's own sensors pick up: det[i * n + j] is the bands ship i sees ship j in.
	// A warm or cold ship sweeps once every kWarmSenseEvery passes (staggered); in between it keeps
	// what it saw last (out of contact, that is only long-range radar, EM and grav).
	std::vector<uint8_t>& det = ownDetect_;
	std::vector<float>& err = ownError_;
	if (det.size() == nn) {
		prevDetect_.swap(det);
		prevError_.swap(err);
	} else {
		prevDetect_.clear();
		prevError_.clear();
	}
	det.assign(nn, 0);
	err.assign(nn, 0.0f);
	auto sweeps = [&](int i) {
		// Everyone sweeps on a grav pass, so slow grav detections are never skipped.
		return ships_[i].activity == Activity::Hot || gravPass || prevDetect_.size() != nn ||
			   (sensePasses_ + (uint64_t)i) % kWarmSenseEvery == 0;
	};
	auto note = [&](size_t k, uint8_t band, double e) {
		err[k] = det[k] ? std::min(err[k], (float)e) : (float)e;
		det[k] |= band;
	};
	for (int i = 0; i < n; ++i) {
		if (!alive[i]) continue;
		if (!sweeps(i)) {
			for (int j = 0; j < n; ++j) {
				const size_t k = (size_t)i * n + j;
				if (prevDetect_[k]) note(k, prevDetect_[k], prevError_[k]);
			}
			continue;
		}
		const Ship& si = ships_[i];
		const ShipSystems& sys = si.sys;
		const double rPass = sys.sensorRange, rRadar = si.emcon == 0 ? sys.radarRange : 0.0;
		const double rLidar = si.emcon <= 1 ? sys.lidarRange : 0.0, rGrav = sys.gravRange;
		if (rPass <= 0 && rRadar <= 0 && rLidar <= 0 && rGrav <= 0) continue;
		const int paint = si.playerAim >= 0 ? si.playerAim : si.aim;  // lidar follows the guns
		const Vec3& pi = center[i].globalPosition;
		for (int j = 0; j < n; ++j) {
			if (ships_[j].wrecked || ships_[j].side == si.side) continue;
			const size_t k = (size_t)i * n + j;
			const Vec3& pj = center[j].globalPosition;
			const double d = dist(i, j);
			const HullDef& hj = hulls_[ships_[j].hull];
			const double size = std::sqrt(hj.length / kVisualRefLength);
			const double jam = jamCover_[j] || jamHit_[i] ? 1.0 : 0.0;
			// Unattenuated reach in each band.
			double reach[5] = {
				rPass * size,                                                                   // visual
				rPass * kThermalRangeFactor * std::sqrt(heat[j] / kThermalRefHeat),             // thermal
				rRadar * size * std::sqrt(std::sqrt(hj.radarCrossSection)) * (jam ? kJamRadar : 1.0),  // radar
				j == paint ? rLidar * (jam ? kJamLidar : 1.0) : 0.0,                           // lidar
				rPass > 0 ? emission[j] * std::sqrt(rPass / kEMRefSensor) : 0.0,               // EM
			};
			double far = 0;
			for (double r : reach) far = std::max(far, r);
			if (d <= far) {
				double fv = 1, ft = 1;
				if (!nebulae_.empty()) nebulaFactor(pi, pj, fv, ft);
				const double f[5] = {fv, ft, fv, fv, ft};
				const uint8_t bit[5] = {kSenseVisual, kSenseThermal, kSenseRadar, kSenseLidar, kSenseEM};
				const double e[5] = {kErrVisual, kErrThermal, kErrRadar, kErrLidar, kErrEM};
				bool checked = false, blocked = false;
				for (int b = 0; b < 5; ++b) {
					if (d > reach[b] * f[b]) continue;
					if (!checked) blocked = occluded(pi, pj), checked = true;
					if (blocked) break;
					note(k, bit[b], e[b] * d + (b == 3 ? 1.0 : 0.0));
				}
				// A painted ship hears the lidar: a rough bearing on whoever is painting it.
				if (j == paint && rLidar > 0 && !blocked && d <= reach[3] * f[3] && alive[j])
					note((size_t)j * n + i, kSenseEM, kErrEM * d);
			}
			// Grav: through rock and cloud, but only every kGravEvery seconds.
			if (gravPass) {
				const bool g = rGrav > 0 && d <= rGrav * std::sqrt(grav[j] / gravRef);
				gravDetect_[k] = g ? kSenseGrav : 0;
				gravError_[k] = (float)(kErrGrav * d + kErrGravFloor);
			}
			if (gravDetect_[k]) note(k, kSenseGrav, gravError_[k]);
		}
	}
	updateUplink(center, alive);

	// Pooling: a pool is the side (linked ships that transmit) or a proximity group.
	auto shares = [&](int i) { return alive[i] && ships_[i].emcon < 2; };
	auto pool = [&](std::vector<uint8_t>& pb, std::vector<float>& pe, size_t row, int i) {
		for (int j = 0; j < n; ++j) {
			const size_t k = (size_t)i * n + j;
			if (!det[k]) continue;
			const size_t q = row * n + j;
			pe[q] = pb[q] ? std::min(pe[q], err[k]) : err[k];
			pb[q] |= det[k];
		}
	};
	// The side's picture: everything its linked, transmitting ships see.
	std::vector<uint8_t> sideBands((size_t)2 * n, 0);
	std::vector<float> sideErr((size_t)2 * n, 0.0f);
	for (int i = 0; i < n; ++i)
		if (linked_[i] && (shares(i) || i == mothership_[ships_[i].side])) pool(sideBands, sideErr, ships_[i].side, i);
	for (int side = 0; side < 2; ++side) {
		std::vector<Track>& tr = tracks_[side];
		tr.resize(n);
		for (int j = 0; j < n; ++j) {
			if (ships_[j].side == side || ships_[j].wrecked) {
				tr[j] = Track{};
				continue;
			}
			const size_t q = (size_t)side * n + j;
			Refresh(tr[j], sideBands[q], sideErr[q], now, center[j], side, j);
		}
	}
	// What each proximity group sees between its transmitting members.
	std::vector<uint8_t> groupBands(nn, 0);
	std::vector<float> groupErr(nn, 0.0f);
	auto groupOf = [&](int i) { return i < (int)group_.size() ? group_[i] : -1; };
	for (int i = 0; i < n; ++i)
		if (groupOf(i) >= 0 && shares(i)) pool(groupBands, groupErr, groupOf(i), i);
	localTracks_.resize(n);
	for (int i = 0; i < n; ++i) {
		std::vector<Track>& tr = localTracks_[i];
		tr.resize(n);
		const int side = ships_[i].side;
		const bool listening = linked_[i] && ships_[i].emcon < 3;  // linked: it hears the fleet
		for (int j = 0; j < n; ++j) {
			if (!alive[i] || ships_[j].side == side || ships_[j].wrecked) {
				tr[j] = Track{};
				continue;
			}
			// Its own detections, plus the group's (or the fleet's while it can hear it).
			const size_t k = (size_t)i * n + j;
			uint8_t b = det[k];
			float e = err[k];
			auto add = [&](uint8_t ob, float oe) {
				if (!ob) return;
				e = b ? std::min(e, oe) : oe;
				b |= ob;
			};
			if (listening) add(sideBands[(size_t)side * n + j], sideErr[(size_t)side * n + j]);
			else if (groupOf(i) >= 0) add(groupBands[(size_t)groupOf(i) * n + j], groupErr[(size_t)groupOf(i) * n + j]);
			if (listening && !b) tr[j] = tracks_[side][j];  // keeps the fleet's memory too
			else Refresh(tr[j], b, e, now, center[j], side, j);
		}
	}
	senseMissiles(alive);
}

// Missiles and slugs are small: seen by eye and radar much closer than a hull, and a missile under
// power is hot. EM and grav do not pick them up.
bool Battle::seesPoint(int observer, const Vec3& p, double length, double heat) const {
	if (observer < 0 || observer >= (int)ships_.size()) return false;
	const Ship& o = ships_[observer];
	if (o.wrecked || o.sys.destroyed) return false;
	const Vec3 from = world_->centerState(o.body).globalPosition;
	const double dx = p.x - from.x, dy = p.y - from.y, dz = p.z - from.z, d = std::sqrt(dx * dx + dy * dy + dz * dz);
	const double size = std::sqrt(length / kVisualRefLength), rPass = o.sys.sensorRange;
	const bool jammed = observer < (int)jamHit_.size() && jamHit_[observer];
	const double reach[3] = {rPass * size, rPass * kThermalRangeFactor * std::sqrt(std::max(0.0, heat) / kThermalRefHeat),
							 o.emcon == 0 ? o.sys.radarRange * size * (jammed ? kJamRadar : 1.0) : 0.0};
	if (d > std::max({reach[0], reach[1], reach[2]})) return false;
	double fv = 1, ft = 1;
	if (!nebulae_.empty()) nebulaFactor(from, p, fv, ft);
	if (d > reach[0] * fv && d > reach[1] * ft && d > reach[2] * fv) return false;
	return !occluded(from, p);
}

namespace {
bool Has(const std::vector<int>& v, int x) { return std::find(v.begin(), v.end(), x) != v.end(); }
}  // namespace

bool Battle::pointSensed(int ship, const Vec3& p, double length, double heat) const {
	if (seesPoint(ship, p, length, heat)) return true;
	const int g = shipGroup(ship), side = ships_[ship].side;
	const bool listening = shipLinked(ship) && ships_[ship].emcon < 3;
	for (int k = 0; k < (int)ships_.size(); ++k) {
		if (k == ship || ships_[k].side != side || ships_[k].wrecked || ships_[k].emcon >= 2) continue;
		if (!((g >= 0 && shipGroup(k) == g) || (listening && shipLinked(k)))) continue;
		if (seesPoint(k, p, length, heat)) return true;
	}
	return false;
}

bool Battle::missileSeen(int ship, const Missile& mi) const {
	if (Has(mi.seenBy, ship)) return true;
	if (shipLinked(ship) && ships_[ship].emcon < 3 && mi.seenFleet) return true;
	const int g = shipGroup(ship);
	return g >= 0 && Has(mi.seenGroups, g);
}

void Battle::senseMissiles(const std::vector<char>& alive) {
	for (Missile& mi : missiles_) {
		mi.seenBy.clear();
		mi.seenGroups.clear();
		mi.seenFleet = false;
		if (mi.dead) continue;
		const double heat = mi.fuel > 0 ? kMissileBurnHeat : kMissileColdHeat;
		for (int k = 0; k < (int)ships_.size(); ++k) {
			if (!alive[k] || ships_[k].side == mi.side || !seesPoint(k, mi.pos, kMissileLength, heat)) continue;
			mi.seenBy.push_back(k);
			if (ships_[k].emcon >= 2) continue;  // keeps it to itself
			const int g = shipGroup(k);
			if (g >= 0 && !Has(mi.seenGroups, g)) mi.seenGroups.push_back(g);
			if (shipLinked(k)) mi.seenFleet = true;
		}
	}
}

double Battle::seekerReach(int target) const {
	if (target < 0 || target >= (int)ships_.size() || ships_[target].wrecked) return 0;
	const HullDef& h = hulls_[ships_[target].hull];
	const bool screened = target < (int)jamCover_.size() && jamCover_[target];
	const double radar = kSeeker * std::sqrt(h.length / kVisualRefLength) * std::sqrt(std::sqrt(h.radarCrossSection)) * (screened ? kJamRadar : 1.0);
	const double thermal = kSeeker * std::sqrt(std::max(0.0, (double)shipHeat(target)) / kThermalRefHeat);
	return std::max(radar, thermal);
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
