// Economy: gas and metal, gathered by harvesters and carried back to depots (docs/economy.md).
//
// Sources: gas nebulae (gas, without limit), asteroids (metal and a little gas, finite), and wreck
// sections (metal, plus fresh gas that leaks away). A ship's scoops gather gas and its mining rigs
// gather metal whenever a source is in reach and its holds have room. What it carries, and what a
// depot keeps, adds to the ship's mass: a full harvester is slower to accelerate and turn.
//
// Harvest, ferry and unload orders are small state machines run once a second: fly to the source
// (or the depot to load from), gather until full, fly to a depot with room, dock, unload, repeat.
// A ship keeps running its task when it is cut off from the uplink, which is how gas gets out of
// a cloud where no sensor or uplink works.
//
// All amounts are whole tonnes and every pass runs over ships in index order, so it is
// deterministic.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

namespace {
double Dist(const Vec3& a, const Vec3& b) {
	double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
	return std::sqrt(dx * dx + dy * dy + dz * dz);
}
// `from` moved toward `to` until it is `d` short of it (or `from` if they coincide).
Vec3 Toward(const Vec3& to, const Vec3& from, double d) {
	double l = Dist(to, from);
	if (l < 1e-6) return to;
	double t = d / l;  // fraction of the way back from `to`
	return Vec3{to.x + (from.x - to.x) * t, to.y + (from.y - to.y) * t, to.z + (from.z - to.z) * t};
}
long long Total(const long long* c) { return c[kGas] + c[kMetal]; }
// Ships sent to the same place from the same place would park on top of each other: each ship
// gets its own slot, `side` metres apart, across the line it arrives along.
Vec3 Slot(const Vec3& station, const Vec3& target, int ship, double side) {
	double d[3] = {station.x - target.x, station.y - target.y, station.z - target.z};
	double l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	if (l < 1e-6) return station;
	// Horizontal perpendicular (map y is up); straight above or below, use x.
	double px = -d[2], pz = d[0], pl = std::sqrt(px * px + pz * pz);
	if (pl < 1e-6 * l) px = 1, pz = 0, pl = 1;
	double k = ((ship % 7) - 3) * side / pl;
	return Vec3{station.x + px * k, station.y, station.z + pz * k};
}
// Per-second wreck gas leak for the half-life: 1 - 2^(-1/300) is about 0.231%.
constexpr long long kLeakPer100k = 231;
}  // namespace

void Battle::setPool(int ship, long long gas, long long metal) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	Ship& s = ships_[ship];
	long long cap = (long long)s.sys.depotCapacity;
	s.pool[kGas] = std::clamp(gas, 0LL, cap);
	s.pool[kMetal] = std::clamp(metal, 0LL, cap);
	updateMass(ship);
}

void Battle::setCargo(int ship, long long gas, long long metal) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	Ship& s = ships_[ship];
	long long cap = (long long)s.sys.holdCapacity;
	s.cargo[kGas] = std::clamp(gas, 0LL, cap);
	s.cargo[kMetal] = std::clamp(metal, 0LL, cap - s.cargo[kGas]);
	updateMass(ship);
}

bool Battle::spend(int ship, long long gas, long long metal) {
	if (ship < 0 || ship >= (int)ships_.size() || gas < 0 || metal < 0) return false;
	Ship& s = ships_[ship];
	if (s.wrecked || s.pool[kGas] < gas || s.pool[kMetal] < metal) return false;
	s.pool[kGas] -= gas;
	s.pool[kMetal] -= metal;
	if (gas > 0 || metal > 0) updateMass(ship);
	return true;
}

void Battle::orderHarvest(int ship, int want, SourceRef source) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	Ship& s = ships_[ship];
	const HullDef& def = hulls_[s.hull];
	bool canGather = false;
	for (const ModuleDef& m : def.modules) canGather = canGather || m.type == ModuleType::Scoop || m.type == ModuleType::Miner;
	if (!canGather || s.wrecked) return;
	endJob(ship);
	s.task = EconTask::Harvest;
	s.want = want >= 0 && want < kResourceCount ? want : -1;
	s.source = source;
	s.phase = 0;
	s.dock = -1;
	s.playerOrder = true;
	s.playerAim = -1;
	s.ramTarget = -1;
}

void Battle::orderFerry(int ship, int from, int to) {
	const int n = (int)ships_.size();
	if (ship < 0 || ship >= n || from < 0 || from >= n || to < 0 || to >= n || from == to || ship == from || ship == to) return;
	Ship& s = ships_[ship];
	if (s.wrecked || ships_[from].side != s.side || ships_[to].side != s.side) return;
	endJob(ship);
	s.task = EconTask::Ferry;
	s.from = from;
	s.to = to;
	s.phase = 0;
	s.dock = from;
	s.playerOrder = true;
	s.playerAim = -1;
	s.ramTarget = -1;
}

void Battle::orderUnload(int ship, int depot) {
	if (ship < 0 || ship >= (int)ships_.size() || ships_[ship].wrecked) return;
	Ship& s = ships_[ship];
	endJob(ship);
	s.task = EconTask::Unload;
	s.phase = 1;
	s.dock = depot >= 0 && depot < (int)ships_.size() && ships_[depot].side == s.side ? depot : -1;
	s.playerOrder = true;
	s.playerAim = -1;
	s.ramTarget = -1;
}

void Battle::updateMass(int i) {
	Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	// Cargo sits in the holds, pools in the depots, each spread over its modules by volume.
	double extra = 0, com[3] = {def.mass * (double)def.centerOfMass.x, def.mass * (double)def.centerOfMass.y,
								 def.mass * (double)def.centerOfMass.z};
	struct Part {
		double m;
		b3Vec3 half, center;
	};
	std::vector<Part> parts;
	for (int kind = 0; kind < 2; ++kind) {
		ModuleType type = kind == 0 ? ModuleType::Hold : ModuleType::Depot;
		double load = 1000.0 * (double)(kind == 0 ? Total(s.cargo) : Total(s.pool));
		if (load <= 0) continue;
		double vol = 0;
		for (const ModuleDef& m : def.modules)
			if (m.type == type) vol += m.half.x * m.half.y * m.half.z;
		if (vol <= 0) continue;
		for (const ModuleDef& m : def.modules) {
			if (m.type != type) continue;
			double pm = load * (m.half.x * m.half.y * m.half.z) / vol;
			parts.push_back(Part{pm, m.half, m.center});
			extra += pm;
			com[0] += pm * m.center.x;
			com[1] += pm * m.center.y;
			com[2] += pm * m.center.z;
		}
	}
	if (s.wrecked) return;
	if (extra <= 0) {
		s.mass = def.mass;
		s.inertia = def.inertia;
		s.turnScale = 1;
		world_->setMassData(s.body, def.mass, def.centerOfMass, def.inertia);
		return;
	}
	const double total = def.mass + extra;
	b3Vec3 c = {(float)(com[0] / total), (float)(com[1] / total), (float)(com[2] / total)};
	// Design inertia moved to the new centre, plus each load as a solid box (parallel axis).
	double I[3][3] = {{def.inertia.cx.x, def.inertia.cy.x, def.inertia.cz.x},
					  {def.inertia.cx.y, def.inertia.cy.y, def.inertia.cz.y},
					  {def.inertia.cx.z, def.inertia.cy.z, def.inertia.cz.z}};
	auto shift = [&](double m, const double r[3]) {
		double r2 = r[0] * r[0] + r[1] * r[1] + r[2] * r[2];
		for (int a = 0; a < 3; ++a)
			for (int b = 0; b < 3; ++b) I[a][b] += m * ((a == b ? r2 : 0.0) - r[a] * r[b]);
	};
	double d0[3] = {(double)def.centerOfMass.x - c.x, (double)def.centerOfMass.y - c.y, (double)def.centerOfMass.z - c.z};
	shift(def.mass, d0);
	for (const Part& p : parts) {
		const b3Vec3& h = p.half;
		I[0][0] += p.m / 3.0 * (h.y * h.y + h.z * h.z);
		I[1][1] += p.m / 3.0 * (h.x * h.x + h.z * h.z);
		I[2][2] += p.m / 3.0 * (h.x * h.x + h.y * h.y);
		double r[3] = {(double)p.center.x - c.x, (double)p.center.y - c.y, (double)p.center.z - c.z};
		shift(p.m, r);
	}
	s.mass = (float)total;
	s.inertia.cx = b3Vec3{(float)I[0][0], (float)I[1][0], (float)I[2][0]};
	s.inertia.cy = b3Vec3{(float)I[0][1], (float)I[1][1], (float)I[2][1]};
	s.inertia.cz = b3Vec3{(float)I[0][2], (float)I[1][2], (float)I[2][2]};
	double maxDef = std::max({def.inertia.cx.x, def.inertia.cy.y, def.inertia.cz.z});
	double maxNow = std::max({I[0][0], I[1][1], I[2][2]});
	s.turnScale = (float)(maxDef / maxNow);
	world_->setMassData(s.body, s.mass, c, s.inertia);
}

void Battle::addSalvage(int ship, const std::vector<uint32_t>& sections) {
	Ship& s = ships_[ship];
	const HullDef& def = hulls_[s.hull];
	double vol = 0;
	for (const HullBox& b : def.boxes) vol += b.half.x * b.half.y * b.half.z;
	const double tonnes = def.mass / 1000.0;
	// A derelict breaking up shares out what is left of its salvage; a ship blown straight to
	// debris gives the fresh share and loses whatever was in its holds and depots.
	double metal = tonnes * kSalvageMetalShare, gas = tonnes * kSalvageGasShare;
	if (s.salvage >= 0) {
		Salvage& d = salvage_[s.salvage];
		metal = (double)d.metal;
		gas = (double)d.gas;
		d.metal = d.gas = 0;
	}
	for (size_t k = 0; k < sections.size() && k < def.boxes.size(); ++k) {
		const HullBox& b = def.boxes[k];
		double share = vol > 0 ? b.half.x * b.half.y * b.half.z / vol : 0;
		Salvage v{sections[k], ship, (long long)(metal * share), (long long)(gas * share)};
		if (v.metal > 0 || v.gas > 0) salvage_.push_back(v);
	}
	for (int r = 0; r < kResourceCount; ++r) s.cargo[r] = s.pool[r] = 0;
	s.task = EconTask::None;
}

int Battle::shipSalvage(int ship) const { return ship >= 0 && ship < (int)ships_.size() && ships_[ship].derelict ? ships_[ship].salvage : -1; }

double Battle::salvageRadius(int k) const {
	const Salvage& v = salvage_[k];
	return v.debris == kNoDebris ? 0.5 * hulls_[ships_[v.ship].hull].length : 0.0;
}

Vec3 Battle::salvagePosition(int k) const {
	if (salvage_[k].debris == kNoDebris) {  // a derelict hull
		const Ship& s = ships_[salvage_[k].ship];
		return s.broken ? s.last.position : world_->centerState(s.body).globalPosition;
	}
	uint32_t id = salvage_[k].debris;
	const DebrisRecord& r = debris_->record(id);
	if (r.flags & DebrisRecord::kAwake) return world_->centerState(debris_->bodyOf(id)).globalPosition;
	return debris_->positionAt(id, time());
}

bool Battle::sourceHas(const SourceRef& src, int want) const {
	auto has = [&](long long gas, long long metal) {
		return want == kGas ? gas > 0 : want == kMetal ? metal > 0 : gas + metal > 0;
	};
	switch (src.kind) {
		case SourceRef::Nebula:
			return src.index >= 0 && src.index < (int)nebulae_.size() && nebulae_[src.index].gas > 0 && want != kMetal;
		case SourceRef::Asteroid:
			return src.index >= 0 && src.index < (int)reserve_.size() && has(reserve_[src.index][kGas], reserve_[src.index][kMetal]);
		case SourceRef::Wreck:
			return src.index >= 0 && src.index < (int)salvage_.size() && has(salvage_[src.index].gas, salvage_[src.index].metal);
		default: return false;
	}
}

// Nearest source with something the ship can gather (and wants). Nebulae count from their edge.
bool Battle::pickSource(int i, const Vec3& p) {
	Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	bool scoop = false, miner = false;
	for (const ModuleDef& m : def.modules) {
		scoop = scoop || m.type == ModuleType::Scoop;
		miner = miner || m.type == ModuleType::Miner;
	}
	// What the ship can use: scoops take gas from anywhere, rigs take metal from rocks and wrecks.
	int want = s.want;
	if (!miner && want == kMetal) return false;
	if (!scoop && want == kGas) return false;
	if (want < 0) want = scoop && miner ? -1 : scoop ? kGas : kMetal;
	SourceRef best;
	double bestD = INFINITY;
	auto consider = [&](int kind, int index, double d) {
		SourceRef r{kind, index};
		if (d < bestD && sourceHas(r, want)) {
			bestD = d;
			best = r;
		}
	};
	for (int k = 0; k < (int)nebulae_.size(); ++k)
		if (scoop) consider(SourceRef::Nebula, k, std::max(0.0, Dist(p, nebulae_[k].center) - nebulae_[k].radius));
	const auto& rocks = nav_.obstacles();
	for (int k = 0; k < (int)rocks.size(); ++k) {
		// A rock with only gas left is no use to a ship without a scoop, and vice versa.
		bool useful = (miner && reserve_[k][kMetal] > 0 && want != kGas) || (scoop && reserve_[k][kGas] > 0 && want != kMetal);
		if (useful) consider(SourceRef::Asteroid, k, std::max(0.0, Dist(p, rocks[k].center) - rocks[k].radius));
	}
	for (int k = 0; k < (int)salvage_.size(); ++k) {
		bool useful = (miner && salvage_[k].metal > 0 && want != kGas) || (scoop && salvage_[k].gas > 0 && want != kMetal);
		if (useful) consider(SourceRef::Wreck, k, Dist(p, salvagePosition(k)));
	}
	s.source = best;
	return best.kind != SourceRef::None;
}

// Where to park to work a source.
Vec3 Battle::sourceStation(int i, const SourceRef& src, const Vec3& p) const {
	const Ship& s = ships_[i];
	const double half = 0.5 * hulls_[s.hull].length;
	const double reach = std::max(s.sys.minerRange, s.sys.scoopRange);
	switch (src.kind) {
		case SourceRef::Nebula: {
			const NebulaDef& n = nebulae_[src.index];
			double d = Dist(p, n.center);
			if (d < 0.6 * n.radius) return p;  // already well inside: stay
			return Slot(Toward(n.center, p, 0.5 * n.radius), n.center, i, 8.0 * half);
		}
		case SourceRef::Asteroid: {
			// Along the surface: slots are short arcs, so keep them within the rig's reach.
			// Park outside the course planner's clearance (0.6 length + 300 m), inside the rig's reach.
			const AsteroidDef& a = nav_.obstacles()[src.index];
			const double off = a.radius + std::max(half + 0.5 * reach, 1.2 * half + 350.0);
			Vec3 st = Slot(Toward(a.center, p, off), a.center, i, 4.0 * half);
			return Toward(a.center, st, off);
		}
		case SourceRef::Wreck: {
			Vec3 w = salvagePosition(src.index);
			const double r = salvageRadius(src.index);
			return Slot(Toward(w, p, r + half + 0.5 * reach), w, i, 0.12 * reach);
		}
		default: return p;
	}
}

// Nearest friendly depot with room for something in the hold.
int Battle::pickDepot(int i, const Vec3& p, int exclude) const {
	const Ship& s = ships_[i];
	int best = -1;
	double bestD = INFINITY;
	for (int k = 0; k < (int)ships_.size(); ++k) {
		const Ship& d = ships_[k];
		if (k == i || k == exclude || d.wrecked || d.sys.destroyed || d.side != s.side || d.sys.depotCapacity <= 0) continue;
		long long cap = (long long)d.sys.depotCapacity;
		bool room = (s.cargo[kGas] > 0 && d.pool[kGas] < cap) || (s.cargo[kMetal] > 0 && d.pool[kMetal] < cap);
		if (!room) continue;
		double dist = Dist(p, world_->centerState(d.body).globalPosition);
		if (dist < bestD) {
			bestD = dist;
			best = k;
		}
	}
	return best;
}

void Battle::gather(int i, const Vec3& p) {
	Ship& s = ships_[i];
	const ShipSystems& sys = s.sys;
	if (sys.scoopRate <= 0 && sys.minerRate <= 0) return;
	if (s.cruise != Cruise::Off) return;  // the drive is too hot to work a source
	const long long cap = (long long)sys.holdCapacity;
	const double half = 0.5 * hulls_[s.hull].length;
	auto room = [&]() { return std::max(0LL, cap - Total(s.cargo)); };
	auto take = [&](long long& stock, int r, long long rate) {
		long long t = std::min({stock, rate, room()});
		if (t <= 0) return 0LL;
		stock -= t;
		s.cargo[r] += t;
		return t;
	};
	long long gasLeft = (long long)sys.scoopRate, metalLeft = (long long)sys.minerRate;
	// A harvest after one resource gathers only that one.
	if (s.task == EconTask::Harvest && s.want == kGas) metalLeft = 0;
	if (s.task == EconTask::Harvest && s.want == kMetal) gasLeft = 0;
	// The task's source first, then anything else in reach.
	auto inReach = [&](const SourceRef& src, double range) {
		switch (src.kind) {
			case SourceRef::Nebula: return gasNebulaAt(p) == src.index;
			case SourceRef::Asteroid: {
				const AsteroidDef& a = nav_.obstacles()[src.index];
				return Dist(p, a.center) <= a.radius + half + range;
			}
			case SourceRef::Wreck: return Dist(p, salvagePosition(src.index)) <= salvageRadius(src.index) + half + range;
			default: return false;
		}
	};
	auto work = [&](const SourceRef& src) {
		if (room() <= 0) return;
		switch (src.kind) {
			case SourceRef::Nebula:
				if (gasLeft > 0 && inReach(src, sys.scoopRange)) {
					long long rate = (long long)(sys.scoopRate * nebulae_[src.index].gas);
					long long unlimited = rate;
					gasLeft -= take(unlimited, kGas, rate);
				}
				break;
			case SourceRef::Asteroid:
				if (metalLeft > 0 && inReach(src, sys.minerRange)) metalLeft -= take(reserve_[src.index][kMetal], kMetal, metalLeft);
				if (gasLeft > 0 && inReach(src, sys.scoopRange)) gasLeft -= take(reserve_[src.index][kGas], kGas, gasLeft);
				break;
			case SourceRef::Wreck:
				if (metalLeft > 0 && inReach(src, sys.minerRange)) metalLeft -= take(salvage_[src.index].metal, kMetal, metalLeft);
				if (gasLeft > 0 && inReach(src, sys.scoopRange)) gasLeft -= take(salvage_[src.index].gas, kGas, gasLeft);
				break;
			default: break;
		}
	};
	const long long before = Total(s.cargo);
	if (s.task == EconTask::Harvest && s.source.kind != SourceRef::None) work(s.source);
	int neb = gasNebulaAt(p);
	if (neb >= 0) work(SourceRef{SourceRef::Nebula, neb});
	const double reach = std::max(sys.minerRange, sys.scoopRange);
	const auto& rocks = nav_.obstacles();
	for (int k = 0; k < (int)rocks.size() && room() > 0 && (gasLeft > 0 || metalLeft > 0); ++k)
		if (Dist(p, rocks[k].center) <= rocks[k].radius + half + reach) work(SourceRef{SourceRef::Asteroid, k});
	for (int k = 0; k < (int)salvage_.size() && room() > 0 && (gasLeft > 0 || metalLeft > 0); ++k)
		if ((salvage_[k].metal > 0 || salvage_[k].gas > 0) && Dist(p, salvagePosition(k)) <= salvageRadius(k) + half + reach)
			work(SourceRef{SourceRef::Wreck, k});
	if (Total(s.cargo) != before) updateMass(i);
}

void Battle::econTask(int i, const std::vector<Vec3>& pos) {
	Ship& s = ships_[i];
	const Vec3& p = pos[i];
	const double half = 0.5 * hulls_[s.hull].length;
	const long long cap = (long long)s.sys.holdCapacity;
	auto idle = [&]() {
		s.task = EconTask::None;
		s.playerOrder = false;
		s.hasTarget = false;
		s.path.clear();
		s.dock = -1;
	};
	auto depotOk = [&](int d) {
		return d >= 0 && d < (int)ships_.size() && !ships_[d].wrecked && !ships_[d].sys.destroyed &&
			   ships_[d].side == s.side && ships_[d].sys.depotCapacity > 0;
	};
	auto dockDist = [&](int d) { return 0.5 * hulls_[ships_[d].hull].length + ships_[d].sys.depotRange + half; };
	// Fly to depot `d`; true when docked.
	auto approach = [&](int d) {
		const Vec3& dp = pos[d];
		double dist = Dist(p, dp);
		if (dist <= dockDist(d)) {
			s.hasTarget = false;  // hold here alongside
			s.path.clear();
			return true;
		}
		Vec3 station = Toward(dp, p, 0.5 * hulls_[ships_[d].hull].length + 0.5 * ships_[d].sys.depotRange + half);
		setCourse(i, Slot(station, dp, i, 0.25 * ships_[d].sys.depotRange));
		return false;
	};
	// Move cargo between this ship's hold and depot `d` at the depot's rate. Returns tonnes moved.
	auto transfer = [&](int d, bool unload) {
		Ship& dep = ships_[d];
		long long rate = std::max(1LL, (long long)dep.sys.depotRate);
		long long dcap = (long long)dep.sys.depotCapacity;
		long long moved = 0;
		for (int pass = 0; pass < 2 && rate > 0; ++pass) {
			for (int r = 0; r < kResourceCount && rate > 0; ++r) {
				// First pass: share the rate between the two resources; second: use what is left.
				long long quota = pass == 0 ? (rate + 1) / 2 : rate;
				long long t = unload ? std::min({quota, s.cargo[r], dcap - dep.pool[r]})
									 : std::min({quota, dep.pool[r], cap - Total(s.cargo)});
				if (t <= 0) continue;
				if (unload) {
					s.cargo[r] -= t;
					dep.pool[r] += t;
				} else {
					s.cargo[r] += t;
					dep.pool[r] -= t;
				}
				rate -= t;
				moved += t;
			}
		}
		if (moved > 0) {
			updateMass(i);
			updateMass(d);
		}
		return moved;
	};

	s.playerOrder = true;  // a task outranks the script, like a move order
	switch (s.task) {
		case EconTask::Harvest: {
			if (s.phase == 0) {
				if (cap <= 0 || Total(s.cargo) >= cap) {
					s.phase = 1;
					s.dock = -1;
					break;
				}
				if (!sourceHas(s.source, s.want) && !pickSource(i, p)) {
					// Nothing left to gather: bring home what we have, else stop.
					if (Total(s.cargo) > 0) {
						s.phase = 1;
						s.dock = -1;
					} else {
						idle();
					}
					break;
				}
				Vec3 station = sourceStation(i, s.source, p);
				if (Dist(station, p) > 0.5 * half + 50.0) setCourse(i, station);
				else {
					s.hasTarget = false;
					s.path.clear();
				}
			}
			if (s.phase == 1) {
				if (Total(s.cargo) <= 0) {
					s.phase = 0;
					s.dock = -1;
					break;
				}
				if (!depotOk(s.dock)) s.dock = pickDepot(i, p, -1);
				if (s.dock < 0) {  // nowhere with room: wait where we are
					s.hasTarget = false;
					s.path.clear();
					break;
				}
				if (approach(s.dock) && transfer(s.dock, true) == 0 && Total(s.cargo) > 0) s.dock = -1;  // full: try another
			}
			break;
		}
		case EconTask::Ferry: {
			if (!depotOk(s.from) || !depotOk(s.to)) {
				idle();
				break;
			}
			if (s.phase == 0) {
				s.dock = s.from;
				bool full = cap <= 0 || Total(s.cargo) >= cap;
				if (!full && approach(s.from)) {
					long long moved = transfer(s.from, false);
					full = Total(s.cargo) >= cap;
					if (moved == 0 && Total(s.cargo) > 0) full = true;  // source empty: deliver what we have
				}
				if (full) s.phase = 1;
			}
			if (s.phase == 1) {
				s.dock = s.to;
				if (Total(s.cargo) <= 0) {
					s.phase = 0;
					break;
				}
				if (approach(s.to)) {
					long long moved = transfer(s.to, true);
					if (Total(s.cargo) <= 0 || moved == 0) s.phase = 0;  // empty, or `to` is full: go round again
				}
			}
			break;
		}
		case EconTask::Unload: {
			if (Total(s.cargo) <= 0) {
				idle();
				break;
			}
			if (!depotOk(s.dock)) s.dock = pickDepot(i, p, -1);
			if (s.dock < 0) {
				idle();
				break;
			}
			if (approach(s.dock) && transfer(s.dock, true) == 0) idle();
			break;
		}
		default: break;
	}
}

void Battle::economy() {
	const int n = (int)ships_.size();
	// Wreck gas leaks away.
	for (Salvage& v : salvage_)
		if (v.gas > 0) v.gas -= std::max(1LL, v.gas * kLeakPer100k / 100000);
	std::vector<Vec3> pos(n);
	for (int i = 0; i < n; ++i)
		if (!ships_[i].wrecked) pos[i] = world_->centerState(ships_[i].body).globalPosition;
	for (int i = 0; i < n; ++i) {
		Ship& s = ships_[i];
		if (s.wrecked || s.sys.destroyed) continue;
		// Damage takes capacity away: what no longer fits is lost.
		bool changed = false;
		long long hcap = (long long)s.sys.holdCapacity, dcap = (long long)s.sys.depotCapacity;
		if (Total(s.cargo) > hcap) {
			long long over = Total(s.cargo) - hcap;
			long long g = std::min(over, s.cargo[kGas]);
			s.cargo[kGas] -= g;
			s.cargo[kMetal] -= over - g;
			changed = true;
		}
		for (int r = 0; r < kResourceCount; ++r)
			if (s.pool[r] > dcap) {
				s.pool[r] = dcap;
				changed = true;
			}
		if (changed) updateMass(i);
		gather(i, pos[i]);
		if (s.task != EconTask::None) econTask(i, pos);
	}
}

}  // namespace usg
