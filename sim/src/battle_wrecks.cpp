// Wrecks (docs/wrecks.md): what happens to a ship when it is put out of action.
//
// A ship whose structure reaches zero, or whose crew is all dead, is disabled but holds together:
// a derelict. It stays a physics body and drifts, keeps its module damage, cargo and surviving
// crew, takes hits and collisions, and can be salvaged (and later repaired, recrewed, towed in,
// refurbished or recycled). Only overkill breaks a ship up into debris: structure driven down to
// -kWreckIntegrity of its maximum, by the killing blow or by more damage to the derelict.
// Fighters are too small to leave a hull worth keeping and always break up.
//
// Crew: each crewed hull has a complement. Structure damage kills crew in proportion (most of a
// crew is still alive when the hull is disabled); survivors on a derelict die off slowly, since
// nothing aboard has power; everyone still aboard dies when the hull breaks up.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "usg/battle.h"

namespace usg {

namespace {
// Share of the complement killed by structure damage equal to the ship's whole structure.
constexpr float kCrewLossPerStructure = 0.6f;
// Survivors aboard a derelict: half are lost every this many seconds (no power, no life support).
constexpr double kSurvivorHalfLife = 600.0;
}  // namespace

bool Battle::breaksUp(int i) const {
	const Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	if (def.role == "fighter") return true;
	return s.sys.structure <= -kWreckIntegrity * def.structureHP;
}

void Battle::settleKills() {
	for (size_t k = 0; k < killed_.size(); ++k) {
		const int i = killed_[k];
		Ship& s = ships_[i];
		if (s.broken) continue;
		if (breaksUp(i))
			breakUp(i);
		else if (!s.derelict)
			makeDerelict(i);
	}
	killed_.clear();
}

void Battle::makeDerelict(int i) {
	Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	// What was in its holds and depots stays aboard, as part of the hull's salvage.
	const double tonnes = def.mass / 1000.0;
	Salvage v{kNoDebris, i, (long long)(tonnes * kSalvageMetalShare) + s.cargo[kMetal] + s.pool[kMetal],
			  (long long)(tonnes * kSalvageGasShare) + s.cargo[kGas] + s.pool[kGas]};
	for (int r = 0; r < kResourceCount; ++r) s.cargo[r] = s.pool[r] = 0;
	updateMass(i);
	s.salvage = (int)salvage_.size();
	salvage_.push_back(v);

	endJob(i);
	releaseTow(i);
	s.wrecked = true;
	s.derelict = true;
	s.sys.destroyed = true;  // disabled, whatever is left of the structure
	s.sys.Update(def);
	s.cruise = Cruise::Off;  // a spooling drive dies with the ship
	s.hasTarget = false;
	s.path.clear();
	s.leg = 0;
	s.playerOrder = false;
	s.ramTarget = s.playerAim = s.scriptAim = s.aim = -1;
	s.task = EconTask::None;
	s.dock = -1;
	s.throttle = 0;
	totals_.shipsDestroyed++;
	totals_.derelicts++;
	events_.push_back(BattleEvent{BattleEvent::Destroyed, world_->centerState(s.body).globalPosition, def.length, i});
}

void Battle::crewPass() {
	for (int i = 0; i < (int)ships_.size(); ++i) {
		Ship& s = ships_[i];
		if (s.broken) continue;
		const HullDef& def = hulls_[s.hull];
		const float drop = s.lastStructure - s.sys.structure;
		s.lastStructure = s.sys.structure;
		if (def.crew <= 0) continue;
		if (drop > 0 && s.crew > 0) {
			s.crewLoss += (float)def.crew * kCrewLossPerStructure * drop / def.structureHP;
			int dead = std::min(s.crew, (int)s.crewLoss);
			s.crewLoss -= (float)dead;
			s.crew -= dead;
			totals_.crewLost += dead;
		}
		if (s.crew == 0 && !s.wrecked) killed_.push_back(i);  // nobody left to fly it
	}
	if (!killed_.empty()) settleKills();
}

void Battle::survivorPass() {
	const float share = (float)(1.0 - std::exp2(-(double)kEconEvery * kDt / kSurvivorHalfLife));
	for (int i = 0; i < (int)ships_.size(); ++i) {
		Ship& s = ships_[i];
		if (!s.derelict) continue;
		if (s.crew > 0) {
			s.crewLoss += (float)s.crew * share;
			int dead = std::min(s.crew, (int)s.crewLoss);
			s.crewLoss -= (float)dead;
			s.crew -= dead;
			totals_.crewLost += dead;
		}
		// Stripped bare by salvage: nothing is left holding it together.
		if (s.salvage >= 0 && salvage_[s.salvage].metal <= 0 && s.yardWork == YardWork::None) {
			s.sys.structure = -kWreckIntegrity * hulls_[s.hull].structureHP;
			killed_.push_back(i);
		}
	}
	if (!killed_.empty()) settleKills();
}

}  // namespace usg

// ---------------------------------------------------------------------------------------------
// Repair, crew and salvage work.

namespace usg {

namespace {
double WDist(const Vec3& a, const Vec3& b) {
	double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
	return std::sqrt(dx * dx + dy * dy + dz * dz);
}
Vec3 WToward(const Vec3& to, const Vec3& from, double d) {
	double l = WDist(to, from);
	if (l < 1e-6) return to;
	double t = d / l;
	return Vec3{to.x + (from.x - to.x) * t, to.y + (from.y - to.y) * t, to.z + (from.z - to.z) * t};
}
constexpr double kTowOmega = 0.4;  // rad/s: stiffness of a tow line (critically damped spring)
}  // namespace

void Battle::setReserve(int ship, int crew) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	ships_[ship].reserve = std::clamp(crew, 0, hulls_[ships_[ship].hull].berths);
}

void Battle::releaseTow(int i) {
	Ship& s = ships_[i];
	if (s.towing >= 0) ships_[s.towing].towedBy = -1;
	if (s.towedBy >= 0) ships_[s.towedBy].towing = -1;
	s.towing = s.towedBy = -1;
}

void Battle::endJob(int i) {
	if (i < 0 || i >= (int)ships_.size()) return;
	Ship& s = ships_[i];
	if (s.towing >= 0) {
		ships_[s.towing].towedBy = -1;
		s.towing = -1;
	}
	s.job = Job::None;
	s.jobTarget = s.jobYard = -1;
}

bool Battle::startJob(int i, Job job, int target) {
	if (i < 0 || i >= (int)ships_.size() || target < 0 || target >= (int)ships_.size() || i == target) return false;
	Ship& s = ships_[i];
	if (s.wrecked || ships_[target].broken) return false;
	endJob(i);
	s.task = EconTask::None;
	s.playerAim = s.ramTarget = -1;
	s.job = job;
	s.jobTarget = target;
	s.phase = 0;
	s.playerOrder = true;
	return true;
}

void Battle::orderRepair(int ship, int target) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	if (target < 0 || target >= (int)ships_.size()) return;
	if (!ships_[target].derelict && ships_[target].side != ships_[ship].side) return;  // not the enemy's working ships
	startJob(ship, Job::Repair, target);
}

void Battle::orderRecrew(int ship, int target) {
	if (target < 0 || target >= (int)ships_.size() || ship < 0 || ship >= (int)ships_.size()) return;
	if (!ships_[target].derelict && ships_[target].side != ships_[ship].side) return;
	if (hulls_[ships_[target].hull].crew <= 0) return;  // unmanned
	startJob(ship, Job::Recrew, target);
}

void Battle::orderRescue(int ship, int target) {
	if (target < 0 || target >= (int)ships_.size() || !ships_[target].derelict) return;
	startJob(ship, Job::Rescue, target);
}

void Battle::orderTow(int ship, int target, const Vec3& to) {
	if (target < 0 || target >= (int)ships_.size() || !ships_[target].derelict) return;
	if (startJob(ship, Job::Tow, target)) ships_[ship].jobPoint = clampToMap(to);
}

void Battle::orderRefurbish(int ship, int target, int yard) {
	if (target < 0 || target >= (int)ships_.size() || !ships_[target].derelict) return;
	if (startJob(ship, Job::Refurbish, target)) ships_[ship].jobYard = yard;
}

void Battle::orderRecycle(int ship, int target, int yard) {
	if (target < 0 || target >= (int)ships_.size() || !ships_[target].derelict) return;
	if (startJob(ship, Job::Recycle, target)) ships_[ship].jobYard = yard;
}

float Battle::repair(int by, int t, float budget) {
	Ship& r = ships_[by];
	Ship& s = ships_[t];
	const HullDef& def = hulls_[s.hull];
	const double shipTonnes = def.mass / 1000.0;
	// Metal on hand: the depot first, then the hold.
	auto metal = [&] { return r.pool[kMetal] + r.cargo[kMetal]; };
	auto pay = [&](double tonnes) {
		r.repairDebt += (float)tonnes;
		long long whole = (long long)r.repairDebt;
		r.repairDebt -= (float)whole;
		long long fromPool = std::min(whole, r.pool[kMetal]);
		r.pool[kMetal] -= fromPool;
		r.cargo[kMetal] -= std::min(whole - fromPool, r.cargo[kMetal]);
	};
	float used = 0;
	auto fix = [&](float& hp, float maxHp, double tonnesPerHp) {
		float need = maxHp - hp;
		if (need <= 0 || budget - used <= 0) return;
		double affordable = tonnesPerHp > 0 ? (metal() + 1 - r.repairDebt) / tonnesPerHp : INFINITY;
		float h = (float)std::min<double>({(double)need, (double)(budget - used), affordable});
		if (h <= 0) return;
		hp += h;
		used += h;
		pay(h * tonnesPerHp);
	};
	fix(s.sys.structure, def.structureHP, kRepairMetal * shipTonnes / def.structureHP);
	if (s.sys.structure >= def.structureHP)  // structure first, then modules in order
		for (size_t m = 0; m < def.modules.size(); ++m)
			fix(s.sys.hp[m], def.modules[m].hp, kRepairMetal * def.modules[m].mass / 1000.0 / def.modules[m].hp);
	if (used > 0) {
		s.lastStructure = s.sys.structure;
		s.sys.Update(def);
		updateMass(by);
	}
	return used;
}

static bool FullyRepaired(const HullDef& def, const ShipSystems& sys) {
	if (sys.structure < def.structureHP) return false;
	for (size_t m = 0; m < def.modules.size(); ++m)
		if (sys.hp[m] < def.modules[m].hp) return false;
	return true;
}

int Battle::takeCrew(int from, int to, int count) {
	Ship& d = ships_[from];
	Ship& r = ships_[to];
	int n = std::min(count, d.crew);
	if (d.side == r.side) n = std::min(n, hulls_[r.hull].berths - r.reserve);
	if (n <= 0) return 0;
	d.crew -= n;
	if (d.side == r.side) {
		r.reserve += n;
		totals_.rescued += n;
	} else {
		totals_.prisoners += n;
	}
	return n;
}

void Battle::claim(int i, int side) {
	Ship& s = ships_[i];
	if (s.side == side) return;
	s.side = side;  // boarded: the hull is ours, though it may not run yet
	totals_.captured++;
}

void Battle::revive(int i, int side) {
	Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	claim(i, side);
	totals_.revived++;
	s.side = side;
	s.wrecked = s.derelict = false;
	s.sys.destroyed = false;
	s.sys.Update(def);
	if (s.salvage >= 0) salvage_[s.salvage].metal = salvage_[s.salvage].gas = 0;  // a ship again, not scrap
	s.salvage = -1;
	s.crewLoss = 0;
	s.lastStructure = s.sys.structure;
	s.fireAtWill = true;
	s.holdFire = false;
	s.playerOrder = false;
	s.hasTarget = false;
	releaseTow(i);
	updateMass(i);
	events_.push_back(BattleEvent{BattleEvent::Revived, world_->centerState(s.body).globalPosition, def.length, i});
}

void Battle::wreckJobs() {
	const int n = (int)ships_.size();
	for (int i = 0; i < n; ++i)
		if (ships_[i].job != Job::None) jobStep(i);
	for (int i = 0; i < n; ++i)
		if (ships_[i].yardWork != YardWork::None) yardStep(i);
	// Crew training, and repair bays with nothing else to do mend friendly ships in reach.
	std::vector<char> busy(n, 0);
	for (int i = 0; i < n; ++i) {
		const Ship& s = ships_[i];
		if (s.yardWork != YardWork::None && s.yardBy >= 0) busy[s.yardBy] = 1;
		if (s.job == Job::Repair || s.job == Job::Recrew) busy[i] = 1;
	}
	for (int i = 0; i < n; ++i) {
		Ship& r = ships_[i];
		if (r.wrecked) continue;
		const HullDef& dr = hulls_[r.hull];
		if (dr.berths > 0 && r.reserve < dr.berths && dr.training > 0) {
			r.training += dr.training * (float)(kEconEvery * kDt / 60.0);
			int whole = (int)r.training;
			r.training -= (float)whole;
			r.reserve = std::min(dr.berths, r.reserve + whole);
		}
		if (busy[i] || r.sys.repairRate <= 0 || r.cruise != Cruise::Off) continue;
		const Vec3 p = world_->centerState(r.body).globalPosition;
		float budget = r.sys.repairRate * (float)(kEconEvery * kDt);
		for (int t = 0; t < n && budget > 0; ++t) {
			const Ship& s = ships_[t];
			if (t == i || s.wrecked || s.side != r.side || s.cruise == Cruise::Cruising || FullyRepaired(hulls_[s.hull], s.sys)) continue;
			double reach = 0.5 * (dr.length + hulls_[s.hull].length) + r.sys.repairRange;
			if (WDist(p, world_->centerState(s.body).globalPosition) <= reach) budget -= repair(i, t, budget);
		}
	}
}

void Battle::jobStep(int i) {
	Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	const int t = s.jobTarget;
	auto done = [&] {
		endJob(i);
		s.playerOrder = false;
		s.hasTarget = false;
		s.path.clear();
	};
	if (s.wrecked || t < 0 || ships_[t].broken || ships_[t].recycled) return done();
	Ship& w = ships_[t];
	const HullDef& dw = hulls_[w.hull];
	const Vec3 p = world_->centerState(s.body).globalPosition;
	const Vec3 q = world_->centerState(w.body).globalPosition;
	const double halves = 0.5 * (def.length + dw.length);
	const double gap = WDist(p, q) - halves;
	s.playerOrder = true;
	// Come alongside within `reach` m of its hull; true when there.
	auto alongside = [&](double reach) {
		if (gap <= reach) {
			s.hasTarget = false;
			s.path.clear();
			return true;
		}
		setCourse(i, WToward(q, p, halves + 0.5 * reach));
		s.playerOrder = true;
		return false;
	};
	const float seconds = (float)(kEconEvery * kDt);
	const double crewReach = std::max(1000.0, (double)s.sys.repairRange);
	switch (s.job) {
		case Job::Repair: {
			if (s.sys.repairRate <= 0 || (!w.derelict && w.side != s.side)) return done();
			if (FullyRepaired(dw, w.sys)) return done();
			if (!alongside(s.sys.repairRange)) return;
			if (repair(i, t, s.sys.repairRate * seconds) <= 0) return done();  // out of metal
			return;
		}
		case Job::Recrew: {
			if (!w.derelict && (w.side != s.side || w.wrecked)) return done();
			if (!alongside(crewReach)) return;
			if (w.derelict && w.side != s.side) {  // the enemy's survivors first, then it is ours
				if (w.crew > 0) {
					takeCrew(t, i, kCrewTransferRate * kEconEvery / 30);
					return;
				}
				claim(t, s.side);
			}
			if (w.sys.structure <= 0) {  // patch the hull up first, if we can
				if (s.sys.repairRate <= 0 || repair(i, t, s.sys.repairRate * seconds) <= 0) return done();
				return;
			}
			int move = std::min({kCrewTransferRate * kEconEvery / 30, s.reserve, dw.crew - w.crew});
			s.reserve -= std::max(0, move);
			w.crew += std::max(0, move);
			if (w.derelict && w.crew >= (int)std::ceil(kReviveCrewShare * dw.crew)) revive(t, s.side);
			if (w.crew >= dw.crew || s.reserve <= 0) return done();
			return;
		}
		case Job::Rescue: {
			if (!w.derelict || w.crew <= 0) return done();
			if (!alongside(crewReach)) return;
			if (takeCrew(t, i, kCrewTransferRate * kEconEvery / 30) <= 0) return done();  // berths full
			return;
		}
		case Job::Tow:
		case Job::Refurbish:
		case Job::Recycle: {
			if (!w.derelict || s.sys.repairRate <= 0) return done();  // tugs are ships with a working repair bay
			if (w.towedBy >= 0 && w.towedBy != i) return done();  // someone else has it
			int yard = -1;
			if (s.job != Job::Tow) {
				yard = s.jobYard;
				auto yardOk = [&](int y) {
					return y >= 0 && y < (int)ships_.size() && y != i && !ships_[y].wrecked && ships_[y].side == s.side &&
						   ships_[y].sys.repairRate > 0 && ships_[y].sys.depotCapacity > 0;  // a yard: repair bay and depot
				};
				if (!yardOk(yard)) {  // the nearest friendly yard
					yard = -1;
					double best = INFINITY;
					for (int y = 0; y < (int)ships_.size(); ++y) {
						if (!yardOk(y)) continue;
						double d = WDist(p, world_->centerState(ships_[y].body).globalPosition);
						if (d < best) best = d, yard = y;
					}
					if (yard < 0) return done();
					s.jobYard = yard;
				}
				const Ship& y = ships_[yard];
				const Vec3 yp = world_->centerState(y.body).globalPosition;
				const double reach = 0.5 * (hulls_[y.hull].length + dw.length) + y.sys.repairRange;
				if (WDist(q, yp) <= reach) {  // in the yard's reach: hand it over
					w.yardBy = yard;
					w.yardWork = s.job == Job::Refurbish ? YardWork::Refit : YardWork::Recycle;
					return done();
				}
				// Haul it to the near side of the yard, the wreck trailing behind.
				s.jobPoint = WToward(yp, p, 0.5 * (hulls_[y.hull].length) + 0.5 * y.sys.repairRange);
			}
			if (s.towing < 0) {  // go and get it
				if (!alongside(kTowGap)) return;
				s.towing = t;
				w.towedBy = i;
				s.tether = (float)WDist(p, q);
				s.phase = 1;
			}
			if (s.job == Job::Tow && s.towing >= 0 && WDist(q, s.jobPoint) < halves + kTowGap + 500.0) return done();
			if (s.job == Job::Tow && s.phase == 1) {
				setCourse(i, s.jobPoint);
				s.phase = 2;
			} else if (s.job != Job::Tow) {
				setCourse(i, s.jobPoint);  // the yard moves: re-plan every second
			}
			s.playerOrder = true;
			return;
		}
		default: return done();
	}
}

void Battle::yardStep(int i) {
	Ship& w = ships_[i];
	const HullDef& dw = hulls_[w.hull];
	const int yard = w.yardBy;
	auto stop = [&] {
		w.yardWork = YardWork::None;
		w.yardBy = -1;
	};
	if (w.broken || yard < 0 || ships_[yard].wrecked) return stop();
	Ship& y = ships_[yard];
	const HullDef& dy = hulls_[y.hull];
	const Vec3 yp = world_->centerState(y.body).globalPosition, q = world_->centerState(w.body).globalPosition;
	if (WDist(q, yp) > 0.5 * (dy.length + dw.length) + y.sys.repairRange * 1.5) return stop();  // drifted off
	const float seconds = (float)(kEconEvery * kDt);
	if (w.yardWork == YardWork::Refit) {
		if (!w.derelict && w.side != y.side) return stop();
		if (w.derelict && w.side != y.side) {
			if (w.crew > 0) {
				takeCrew(i, yard, kCrewTransferRate * kEconEvery / 30);
				return;
			}
			claim(i, y.side);
		}
		if (!FullyRepaired(dw, w.sys)) {
			if (repair(yard, i, y.sys.repairRate * seconds) <= 0 && w.sys.structure <= 0) return;  // waiting for metal
		}
		if (w.sys.structure > 0 && w.crew < dw.crew && y.reserve > 0) {
			int move = std::min({kCrewTransferRate * kEconEvery / 30, y.reserve, dw.crew - w.crew});
			y.reserve -= move;
			w.crew += move;
			if (w.derelict && w.crew >= (int)std::ceil(kReviveCrewShare * dw.crew)) revive(i, y.side);
		}
		if (!w.derelict && FullyRepaired(dw, w.sys) && (w.crew >= dw.crew || y.reserve <= 0)) stop();
		return;
	}
	// Recycle: survivors off, then strip it at the depot's rate.
	if (!w.derelict) return stop();
	if (w.crew > 0) {
		takeCrew(i, yard, w.crew);
		w.crewLoss = 0;
		if (w.crew > 0) {  // no berths left: they are put aboard anyway, as passengers lost to the count
			totals_.rescued += w.crew;
			w.crew = 0;
		}
	}
	if (w.recycleLeft < 0) {
		w.recycleLeft = (long long)(kRecycleExtra * dw.mass / 1000.0);
		if (w.salvage >= 0) {
			Salvage& v = salvage_[w.salvage];
			w.recycleLeft += v.metal;
			long long gas = std::min(v.gas, (long long)y.sys.depotCapacity - y.pool[kGas]);
			y.pool[kGas] += std::max(0LL, gas);
			v.metal = v.gas = 0;
		}
	}
	long long rate = std::max(1LL, (long long)std::max(y.sys.depotRate, y.sys.repairRate));
	long long room = (long long)y.sys.depotCapacity - y.pool[kMetal];
	long long take = std::min({rate * kEconEvery / 30, w.recycleLeft, std::max(0LL, room)});
	y.pool[kMetal] += take;
	w.recycleLeft -= take;
	updateMass(yard);
	if (w.recycleLeft > 0) return;
	// Gone: taken apart in the yard. No debris.
	stop();
	releaseTow(i);
	const Vec3 at = q;
	world_->destroy(w.body);
	w.body = BodyHandle{};
	w.last = ShipView{at, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0}};
	w.derelict = false;
	w.broken = true;
	w.recycled = true;
	totals_.recycled++;
	events_.push_back(BattleEvent{BattleEvent::Recycled, at, dw.length, i});
}

void Battle::towForces() {
	// A yard holds what it is working on: tractor beams take out its motion relative to the yard.
	for (int i = 0; i < (int)ships_.size(); ++i) {
		Ship& w = ships_[i];
		if (w.yardWork == YardWork::None || w.broken || w.yardBy < 0 || ships_[w.yardBy].wrecked) continue;
		b3Vec3 dv = b3Sub(steerState_[w.yardBy].linearVelocity, steerState_[i].linearVelocity);
		world_->applyForce(w.body, b3MulSV((float)(w.mass * 2.0 * kTowOmega), dv));
	}
	for (int i = 0; i < (int)ships_.size(); ++i) {
		Ship& s = ships_[i];
		const int t = s.towing;
		if (t < 0) continue;
		Ship& w = ships_[t];
		if (s.wrecked || w.broken || !w.derelict || s.cruise == Cruise::Cruising) {
			releaseTow(i);
			continue;
		}
		const BodyState& a = steerState_[i];
		const BodyState& b = steerState_[t];
		b3Vec3 d = {(float)(b.globalPosition.x - a.globalPosition.x), (float)(b.globalPosition.y - a.globalPosition.y),
					(float)(b.globalPosition.z - a.globalPosition.z)};
		float len = b3Length(d);
		if (len < 1e-3f) continue;
		b3Vec3 n = b3MulSV(1.0f / len, d);
		float stretch = len - s.tether;
		float vn = b3Dot(b3Sub(b.linearVelocity, a.linearVelocity), n);  // > 0: pulling apart
		double ma = s.mass, mb = w.mass, mred = ma * mb / (ma + mb);
		double f = mred * (kTowOmega * kTowOmega * stretch + 2.0 * kTowOmega * vn);
		if (f <= 0) continue;  // a line pulls, it does not push
		world_->applyForce(w.body, b3MulSV((float)-f, n));
		world_->applyForce(s.body, b3MulSV((float)f, n));
	}
}

}  // namespace usg
