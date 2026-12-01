// Uplink: the chain of communication from each ship back to its side's mothership.
//
// The mothership is the root. Ships with a working uplink module relay to each other when they
// are within the shorter of their two ranges. Ships without one (fighters) join through any linked
// uplink ship within that ship's range, but relay nothing. Recomputed on every sensor pass.
//
// Linked ships share their sensors (battle_sensors.cpp) and take player orders. Cut-off ships keep
// their last orders, run their script, and see only with their own sensors.
//
// Losing the mothership (or its command uplink) leaves the side without a chain. The biggest ship
// with a working command uplink takes command after kTakeover seconds, and the chain rebuilds
// around it. When no such ship is left the side is defeated.
#include <cmath>

#include "usg/battle.h"

namespace usg {

void Battle::updateUplink(const std::vector<BodyState>& center, const std::vector<char>& alive) {
	const int n = (int)ships_.size();
	const double now = time();
	linked_.assign(n, 0);
	uplinkParent_.assign(n, -1);
	if (!settings_.uplink) {
		for (int i = 0; i < n; ++i) linked_[i] = alive[i];
		return;
	}
	for (int side = 0; side < 2; ++side) {
		// Find, keep or replace the mothership.
		int root = mothership_[side];
		bool ok = root >= 0 && alive[root] && ships_[root].sys.command;
		if (!ok && !defeated_[side]) {
			int best = -1;
			for (int i = 0; i < n; ++i)
				if (alive[i] && ships_[i].side == side && ships_[i].sys.command &&
					(best < 0 || hulls_[ships_[i].hull].mass > hulls_[ships_[best].hull].mass))
					best = i;
			if (best >= 0) {
				mothership_[side] = root = best;
				ok = true;
				if (uplinkStarted_) {  // a replacement needs time to take command; the first one does not
					takeoverUntil_[side] = now + kTakeover;
					events_.push_back(BattleEvent{BattleEvent::Takeover, center[best].globalPosition,
												  hulls_[ships_[best].hull].length, best});
				}
			} else if (root >= 0) {
				// Had a mothership and lost every ship that could take its place. (A side that never
				// had one, as in some tests, just has no chain.)
				defeated_[side] = true;
				mothership_[side] = -1;
				events_.push_back(BattleEvent{BattleEvent::Defeated, Vec3{0, 0, 0}, 0, side});
			}
		}
		if (!ok || now < takeoverUntil_[side]) continue;

		// Breadth-first from the mothership, in ship order: deterministic.
		std::vector<int> queue{root};
		linked_[root] = 1;
		for (size_t q = 0; q < queue.size(); ++q) {
			const int u = queue[q];
			const float ru = ships_[u].sys.uplinkRange;
			if (ru <= 0) continue;  // fighters do not relay
			const Vec3& pu = center[u].globalPosition;
			for (int v = 0; v < n; ++v) {
				if (linked_[v] || !alive[v] || ships_[v].side != side) continue;
				const float rv = ships_[v].sys.uplinkRange;
				double reach = rv > 0 ? std::min(ru, rv) : ru;
				const Vec3& pv = center[v].globalPosition;
				if (!nebulae_.empty()) reach *= uplinkFactor(pu, pv);  // dense clouds cut the link
				double dx = pv.x - pu.x, dy = pv.y - pu.y, dz = pv.z - pu.z;
				if (dx * dx + dy * dy + dz * dz > reach * reach) continue;
				linked_[v] = 1;
				uplinkParent_[v] = u;
				queue.push_back(v);
			}
		}
	}
	uplinkStarted_ = true;
}

}  // namespace usg
