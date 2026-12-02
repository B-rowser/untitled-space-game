// Production: yards build ships (docs/economy.md, "Production").
//
// A yard (a ship with a depot and a repair bay) keeps a queue of hulls. The head job is paid for
// from the yard's own depot, and its crew taken from the yard's reserve, once both are there; then
// the yard works on it at its repair rate. A finished ship joins the battle at the next sensor
// pass (spawnBuilt, before sense()), so every per-ship table is rebuilt for it in the same tick.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

Battle::BuildCost Battle::buildCost(int hull) const {
	BuildCost c;
	if (hull < 0 || hull >= (int)hulls_.size()) return c;
	const HullDef& d = hulls_[hull];
	// Sublinear in mass, so a cruiser (76 times a frigate's mass) costs about 9 frigates.
	double tonnes = d.mass / 1000.0;
	c.metal = (long long)std::llround(10.0 * std::sqrt(tonnes));
	c.gas = c.metal / 5;
	c.crew = d.crew;
	c.seconds = kBuildBase + c.metal / kBuildMetalPerSec;
	return c;
}

bool Battle::isYard(int ship) const {
	if (ship < 0 || ship >= (int)ships_.size()) return false;
	bool depot = false, bay = false;
	for (const ModuleDef& m : hulls_[ships_[ship].hull].modules) {
		depot = depot || m.type == ModuleType::Depot;
		bay = bay || m.type == ModuleType::Repair;
	}
	return depot && bay;
}

bool Battle::canBuild(int yard, int hull) const {
	if (!isYard(yard) || hull < 0 || hull >= (int)hulls_.size()) return false;
	const Ship& y = ships_[yard];
	if (y.wrecked || y.sys.destroyed || y.sys.repairRate <= 0 || y.sys.depotCapacity <= 0) return false;
	return hulls_[hull].length <= kYardSizeShare * hulls_[y.hull].length;
}

bool Battle::orderBuild(int yard, int hull) {
	if (!canBuild(yard, hull)) return false;
	Ship& y = ships_[yard];
	if ((int)y.builds.size() >= kMaxBuildQueue) return false;
	y.builds.push_back(BuildJob{hull, buildCost(hull).seconds, false});
	return true;
}

void Battle::cancelBuild(int yard, int index) {
	if (yard < 0 || yard >= (int)ships_.size()) return;
	Ship& y = ships_[yard];
	if (index < 0 || index >= (int)y.builds.size()) return;
	const BuildJob& j = y.builds[index];
	if (j.paid && !y.wrecked) {
		BuildCost c = buildCost(j.hull);
		long long dcap = (long long)y.sys.depotCapacity;
		y.pool[kGas] = std::min(dcap, y.pool[kGas] + c.gas);
		y.pool[kMetal] = std::min(dcap, y.pool[kMetal] + c.metal);
		y.reserve = std::min(hulls_[y.hull].berths, y.reserve + c.crew);
		updateMass(yard);
	}
	y.builds.erase(y.builds.begin() + index);
}

void Battle::production() {
	const double dt = kEconEvery * (double)kDt;
	const int n = (int)ships_.size();
	for (int i = 0; i < n; ++i) {
		Ship& y = ships_[i];
		if (y.builds.empty()) continue;
		if (y.wrecked) {
			y.builds.clear();  // the yard is lost and so is its work
			continue;
		}
		if (y.sys.repairRate <= 0) continue;  // bay out of action: work stops
		BuildJob& j = y.builds.front();
		if (!j.paid) {
			BuildCost c = buildCost(j.hull);
			if (y.reserve < c.crew) continue;
			if (!spend(i, c.gas, c.metal)) continue;
			y.reserve -= c.crew;
			j.paid = true;
		}
		j.left -= dt * y.sys.repairRate / kBuildRate;
		if (j.left <= 0) {
			spawns_.push_back(Spawn{i, j.hull});
			y.builds.erase(y.builds.begin());
		}
	}
}

void Battle::spawnBuilt() {
	std::vector<Spawn> todo;
	todo.swap(spawns_);
	for (const Spawn& sp : todo) {
		const Ship& y = ships_[sp.yard];
		if (y.wrecked) continue;  // lost in the last moments
		int side = y.side;
		BodyState ys = world_->centerState(y.body);
		const HullDef& yd = hulls_[y.hull];
		const HullDef& d = hulls_[sp.hull];
		// Beside the yard, to starboard; then forward along it until clear of every other ship.
		b3Vec3 right = b3RotateVector(ys.rotation, b3Vec3{1, 0, 0});
		b3Vec3 ahead = b3RotateVector(ys.rotation, b3Vec3{0, 0, 1});
		float beam = 0;  // the yard's half-width to starboard, from its hull boxes
		for (const HullBox& b : yd.boxes) beam = std::max(beam, b.center.x + b.half.x);
		double side_off = beam + 0.5 * d.length + 150.0;
		Vec3 p{};
		for (int step = 0; step < 60; ++step) {
			double fwd = step * (0.6 * d.length + 60.0);
			p = {ys.globalPosition.x + right.x * side_off + ahead.x * fwd, ys.globalPosition.y + right.y * side_off + ahead.y * fwd,
				 ys.globalPosition.z + right.z * side_off + ahead.z * fwd};
			bool clash = false;
			for (int k = 0; k < (int)ships_.size() && !clash; ++k) {
				if (ships_[k].broken) continue;
				Vec3 q = world_->centerState(ships_[k].body).globalPosition;
				double dx = q.x - p.x, dy = q.y - p.y, dz = q.z - p.z;
				double need = k == sp.yard ? 0.0 : 0.6 * (d.length + hulls_[ships_[k].hull].length) + 30.0;
				clash = dx * dx + dy * dy + dz * dz < need * need;
			}
			if (!clash) break;
		}
		BodyState st{};
		st.globalPosition = p;
		st.rotation = ys.rotation;
		st.linearVelocity = ys.linearVelocity;
		int id = addShip(sp.hull, side, st);
		Ship& s = ships_[id];
		s.reserve = 0;
		if (!setShipScript(id, d.role)) setShipScript(id, "default");
		++totals_.built;
		events_.push_back(BattleEvent{BattleEvent::Built, p, d.length, id});
	}
}

}  // namespace usg
