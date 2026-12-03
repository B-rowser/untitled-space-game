// Activity levels: hot, warm and cold ships in one world (docs/scale.md, "Activity levels").
//
// The design doc's hot, warm and cold regions, done per ship. Positions are doubles everywhere,
// so one physics world covers the map; the saving is in the per-ship work. A ship far from any
// enemy skips fire control and thinks and sweeps its sensors once a second; one that is also idle
// and at rest with nothing moving near it skips steering too. Classification happens at each
// sensor pass from the sim state only, in ship order, so it is deterministic.
#include <cmath>

#include "usg/battle.h"

namespace usg {

void Battle::classifyActivity(const std::vector<BodyState>& center, const std::vector<char>& alive) {
	const int n = (int)ships_.size();
	const double now = time();
	if (!settings_.activity) {
		for (Ship& s : ships_) s.activity = Activity::Hot;
		return;
	}
	auto d2 = [&](int a, int b) {
		const Vec3 &pa = center[a].globalPosition, &pb = center[b].globalPosition;
		double dx = pb.x - pa.x, dy = pb.y - pa.y, dz = pb.z - pa.z;
		return dx * dx + dy * dy + dz * dz;
	};
	auto still = [&](int i) {
		return ships_[i].wrecked || (b3Length(center[i].linearVelocity) < 0.5f && b3Length(center[i].angularVelocity) < 0.01f);
	};
	const double hot2 = kHotRange * kHotRange, quiet2 = kQuietRange * kQuietRange;
	for (int i = 0; i < n; ++i) {
		Ship& s = ships_[i];
		if (!alive[i]) {
			s.activity = Activity::Hot;  // wrecks keep the old path (they do no work anyway)
			continue;
		}
		bool hot = now - s.lastCombat < kOutOfCombat || s.playerAim >= 0 || s.ramTarget >= 0 || s.scriptApproach >= 0 || s.orbiting >= 0 ||
				   s.job != Job::None || s.towing >= 0 || s.towedBy >= 0 || s.yardWork != YardWork::None || s.hiding;
		bool quiet = true;
		for (int j = 0; j < n && !(hot && !quiet); ++j) {
			if (j == i || !alive[j]) continue;
			double dd = d2(i, j);
			if (ships_[j].side != s.side && dd < hot2) hot = true;
			if (quiet && dd < quiet2 && !still(j)) quiet = false;
		}
		// Anything in flight from the other side near it (a slug, a missile): hot, so it can dodge.
		for (size_t k = 0; k < projectiles_.size() && !hot; ++k) {
			const Projectile& p = projectiles_[k];
			if (p.side == s.side) continue;
			double dx = p.pos.x - center[i].globalPosition.x, dy = p.pos.y - center[i].globalPosition.y, dz = p.pos.z - center[i].globalPosition.z;
			hot = dx * dx + dy * dy + dz * dz < hot2;
		}
		for (size_t k = 0; k < missiles_.size() && !hot; ++k) {
			const Missile& m = missiles_[k];
			if (m.side == s.side) continue;
			double dx = m.pos.x - center[i].globalPosition.x, dy = m.pos.y - center[i].globalPosition.y, dz = m.pos.z - center[i].globalPosition.z;
			hot = dx * dx + dy * dy + dz * dz < hot2;
		}
		Activity a = Activity::Hot;
		if (!hot) {
			const bool idle = !s.hasTarget && s.task == EconTask::None && s.cruise == Cruise::Off && !s.playerOrder;
			a = idle && quiet && still(i) ? Activity::Cold : Activity::Warm;
		}
		if (a != Activity::Hot && s.activity == Activity::Hot) s.aim = -1;  // fire control stops for it
		s.activity = a;
	}
}

}  // namespace usg
