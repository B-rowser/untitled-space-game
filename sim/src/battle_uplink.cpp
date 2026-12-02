// Uplink: the chain of communication from each ship back to its side's mothership.
//
// The mothership is the root. Ships with a working uplink module relay to each other when they
// are within the shorter of their two ranges. Ships without one (fighters) join through any linked
// uplink ship within that ship's range, but relay nothing. Recomputed on every sensor pass.
//
// Linked ships share their sensors (battle_sensors.cpp) and take player orders, which travel the
// web at kUplinkSpeed. Ships near each other form proximity groups that pool their sensors whether
// or not they reach the mothership; a cut-off group keeps its last orders and runs its scripts.
//
// Losing the mothership (or its command uplink) leaves the side without a chain. The biggest ship
// with a working command uplink takes command after kTakeover seconds, and the chain rebuilds
// around it. When no such ship is left the side is defeated.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

void Battle::updateUplink(const std::vector<BodyState>& center, const std::vector<char>& alive) {
	const int n = (int)ships_.size();
	const double now = time();
	linked_.assign(n, 0);
	uplinkParent_.assign(n, -1);
	linkDist_.assign(n, 0.0);
	if (!settings_.uplink) {
		for (int i = 0; i < n; ++i) linked_[i] = alive[i];
		formGroups(center, alive);
		return;
	}
	// Relays: held by the lowest-index ship with a working uplink inside the radius, while no enemy
	// ship is inside it.
	for (size_t r = 0; r < relays_.size(); ++r) {
		const RelayDef& rl = relays_[r];
		int holder[2] = {-1, -1};
		for (int i = 0; i < n; ++i) {
			if (!alive[i]) continue;
			const Vec3& p = center[i].globalPosition;
			double dx = p.x - rl.center.x, dy = p.y - rl.center.y, dz = p.z - rl.center.z;
			if (dx * dx + dy * dy + dz * dz > rl.radius * rl.radius) continue;
			int& h = holder[ships_[i].side];
			if (h < 0) h = ships_[i].sys.uplinkRange > 0 && ships_[i].emcon < 3 ? i : -2;
			else if (h == -2 && ships_[i].sys.uplinkRange > 0 && ships_[i].emcon < 3) h = i;
		}
		int now = -1;
		for (int side = 0; side < 2; ++side)
			if (holder[side] >= 0 && holder[1 - side] == -1) now = holder[side];
		const int was = relayHolder_[r];
		if ((was < 0) != (now < 0) || (was >= 0 && now >= 0 && ships_[was].side != ships_[now].side)) {
			if (was >= 0) events_.push_back(BattleEvent{BattleEvent::RelayLost, rl.center, (float)rl.radius, (int)r});
			if (now >= 0) events_.push_back(BattleEvent{BattleEvent::RelayTaken, rl.center, (float)rl.radius, (int)r});
		}
		relayHolder_[r] = now;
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
		// Held relays: subspace puts their holder, and every ship in their range, beside the root.
		for (size_t r = 0; r < relays_.size(); ++r) {
			const int h = relayHolder_[r];
			if (h < 0 || ships_[h].side != side) continue;
			const RelayDef& rl = relays_[r];
			for (int v = 0; v < n; ++v) {
				if (linked_[v] || !alive[v] || ships_[v].side != side || ships_[v].emcon >= 3) continue;
				const Vec3& pv = center[v].globalPosition;
				double dx = pv.x - rl.center.x, dy = pv.y - rl.center.y, dz = pv.z - rl.center.z;
				if (v != h && dx * dx + dy * dy + dz * dz > rl.range * rl.range) continue;
				linked_[v] = 1;
				uplinkParent_[v] = v == h ? root : h;
				linkDist_[v] = 0;  // subspace: no delay
				queue.push_back(v);
			}
		}
		for (size_t q = 0; q < queue.size(); ++q) {
			const int u = queue[q];
			const float ru = ships_[u].sys.uplinkRange;
			if (ru <= 0 || ships_[u].emcon >= 2) continue;  // fighters and quiet ships do not relay
			const Vec3& pu = center[u].globalPosition;
			for (int v = 0; v < n; ++v) {
				if (linked_[v] || !alive[v] || ships_[v].side != side || ships_[v].emcon >= 3) continue;
				const Vec3& pv = center[v].globalPosition;
				const double reach = LinkReach(ru, ships_[v].sys.uplinkRange) * linkScale(u, v, pu, pv);
				double dx = pv.x - pu.x, dy = pv.y - pu.y, dz = pv.z - pu.z;
				const double d2 = dx * dx + dy * dy + dz * dz;
				if (d2 > reach * reach) continue;
				linked_[v] = 1;
				linkDist_[v] = linkDist_[u] + std::sqrt(d2);
				uplinkParent_[v] = u;
				queue.push_back(v);
			}
		}
	}
	uplinkStarted_ = true;
	formGroups(center, alive);
}

// Proximity groups: the web of links regardless of the mothership. Uplink ships within link reach
// of each other join; a fighter joins the nearest uplink ship that reaches it. A group pools its
// sensors. The group holding the mothership is the side's (and the player's) picture.
void Battle::formGroups(const std::vector<BodyState>& center, const std::vector<char>& alive) {
	const int n = (int)ships_.size();
	group_.assign(n, -1);
	std::vector<int> up(n);
	for (int i = 0; i < n; ++i) up[i] = i;
	auto find = [&](int i) {
		while (up[i] != i) i = up[i] = up[up[i]];
		return i;
	};
	auto join = [&](int a, int b) {
		a = find(a), b = find(b);
		if (a != b) up[std::max(a, b)] = std::min(a, b);  // the lowest index names the group
	};
	auto dist2 = [&](int a, int b) {
		const Vec3 &pa = center[a].globalPosition, &pb = center[b].globalPosition;
		double dx = pa.x - pb.x, dy = pa.y - pb.y, dz = pa.z - pb.z;
		return dx * dx + dy * dy + dz * dz;
	};
	for (int u = 0; u < n; ++u) {
		if (!alive[u] || ships_[u].emcon >= 3) continue;  // silent ships are on their own
		const double ru = ships_[u].sys.uplinkRange;
		if (ru > 0) {
			for (int v = u + 1; v < n; ++v) {
				if (!alive[v] || ships_[v].side != ships_[u].side || ships_[v].sys.uplinkRange <= 0 || ships_[v].emcon >= 3) continue;
				if (ships_[u].emcon >= 2 && ships_[v].emcon >= 2) continue;  // two listeners: nobody talks
				const double r = LinkReach(ru, ships_[v].sys.uplinkRange) * linkScale(u, v, center[u].globalPosition, center[v].globalPosition);
				if (dist2(u, v) <= r * r) join(u, v);
			}
		} else {
			int best = -1;
			double bestD = 0;
			for (int v = 0; v < n; ++v) {
				if (!alive[v] || ships_[v].side != ships_[u].side || ships_[v].sys.uplinkRange <= 0 || ships_[v].emcon >= 2) continue;
				const double d = dist2(u, v);
				const double r = ships_[v].sys.uplinkRange * linkScale(u, v, center[u].globalPosition, center[v].globalPosition);
				if (d <= r * r && (best < 0 || d < bestD)) best = v, bestD = d;
			}
			if (best >= 0) join(u, best);
		}
	}
	for (int i = 0; i < n; ++i)
		if (alive[i]) group_[i] = find(i);
}

void Battle::command(int ship, std::function<void()> order) {
	if (ship < 0 || ship >= (int)ships_.size() || !playerCanCommand(ship)) return;
	orders_.push_back(PendingOrder{time() + orderDelay(ship), ship, std::move(order)});
}

int Battle::ordersInFlight(int ship) const {
	int k = 0;
	for (const PendingOrder& o : orders_) k += o.ship == ship;
	return k;
}

// Hand over the orders that have arrived, in the order they were sent. One that arrives at a ship
// no longer on the uplink is lost.
void Battle::deliverOrders() {
	const double now = time();
	std::vector<PendingOrder> due;
	size_t keep = 0;
	for (size_t k = 0; k < orders_.size(); ++k) {
		if (orders_[k].at <= now) due.push_back(std::move(orders_[k]));
		else orders_[keep++] = std::move(orders_[k]);
	}
	orders_.resize(keep);
	for (PendingOrder& o : due)
		if (playerCanCommand(o.ship)) o.apply();
}

double Battle::LinkReach(double relay, double other) { return other > 0 ? std::min(relay, other) : relay; }

bool Battle::linkableAt(int ship, const Vec3& p) const {
	if (ship < 0 || ship >= (int)ships_.size() || ships_[ship].wrecked) return false;
	if (!settings_.uplink) return true;
	if (ships_[ship].emcon >= 3) return false;
	const int side = ships_[ship].side;
	if (mothership_[side] == ship) return true;
	const double own = ships_[ship].sys.uplinkRange;
	for (size_t r = 0; r < relays_.size(); ++r) {
		const int h = relayHolder_[r];
		if (h < 0 || ships_[h].side != side) continue;
		const RelayDef& rl = relays_[r];
		double dx = p.x - rl.center.x, dy = p.y - rl.center.y, dz = p.z - rl.center.z;
		if (dx * dx + dy * dy + dz * dz <= rl.range * rl.range) return true;
	}
	for (int u = 0; u < (int)ships_.size(); ++u) {
		if (u == ship || ships_[u].side != side || ships_[u].wrecked || u >= (int)linked_.size() || !linked_[u]) continue;
		const double ru = ships_[u].sys.uplinkRange;
		if (ru <= 0 || ships_[u].emcon >= 2) continue;
		const Vec3 pu = world_->centerState(ships_[u].body).globalPosition;
		const double reach = LinkReach(ru, own) * linkScale(u, -1, pu, p);
		double dx = p.x - pu.x, dy = p.y - pu.y, dz = p.z - pu.z;
		if (dx * dx + dy * dy + dz * dz <= reach * reach) return true;
	}
	return false;
}

}  // namespace usg
