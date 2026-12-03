// Collisions between ships: avoidance, ramming, and impact damage.
//
// Avoidance: each tick every ship predicts its closest approach to every other ship, given the
// velocity it wants and the other ship's current velocity. If the two would pass closer than a
// safe distance, it adds a sideways (or vertical: this is full 3D) dodge. The dodge is shared by
// mass, so the smaller ship gives way and a capital ship barely moves for a fighter.
//
// Ramming: a ram order turns avoidance off against that one ship, drops the braking curve and
// flies at the lead intercept of the target's track.
//
// Impact damage: Box3D resolves the collision itself. Each ship-ship hit event turns the impact
// energy (reduced mass, approach speed) into a hit at the contact point through face armour and
// modules, the same path as a gun round. The energy is split by size: the smaller ship takes the
// larger share. Damage scales with energy per kilogram of the ship taking it and all of it goes to
// structure (on top of whatever modules the hit reaches), so a head-on frigate collision destroys
// both frigates while a capital ship shrugs off a fighter. There is no special ram bonus: a thick
// bow is what makes a good ram.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

namespace {
constexpr float kImpactMinSpeed = 3.0f;      // m/s, slower contacts are bumps
constexpr double kCrushSpecific = 1500.0;    // J/kg absorbed that equals the ship's whole structure
constexpr float kPenPerSqrtSpecific = 5.0f;  // mm of penetration per sqrt(J/kg)
constexpr float kSafeLengthShare = 0.6f;     // safe distance: this share of both lengths ...
constexpr float kSafeMargin = 20.0f;         // ... plus this, m
constexpr double kFlyPastShare = 3.0;        // attack runs longer than this many standoffs fly past

b3Vec3 Sub(const Vec3& a, const Vec3& b) { return b3Vec3{(float)(a.x - b.x), (float)(a.y - b.y), (float)(a.z - b.z)}; }
Vec3 Add(const Vec3& a, b3Vec3 d) { return Vec3{a.x + d.x, a.y + d.y, a.z + d.z}; }
}  // namespace

// Attack order: keep a course to a point at 80% of gun range from the target (of most guns, re-planned every
// second as it moves), and drop the order when the target dies or is lost.
void Battle::attackCourse(int i, const BodyState& st, int t) {
	Ship& s = ships_[i];
	const bool player = t == s.playerAim;
	const std::vector<Track>& known = knowledge(i);
	// A derelict can be attacked (to deny it to salvage); wrecks are not tracked, so it goes by its body.
	const bool wreck = t >= 0 && t < (int)ships_.size() && ships_[t].derelict;
	if (t >= (int)ships_.size() || (!wreck && (ships_[t].wrecked || ships_[t].sys.destroyed || t >= (int)known.size() || !known[t].known))) {
		if (player) {
			s.playerAim = -1;
			s.playerOrder = false;
		} else {
			s.scriptApproach = -1;
		}
		s.hasTarget = false;
		s.flyPast = false;
		s.path.clear();
		return;
	}
	const bool first = !s.hasTarget;
	if (!first && (tick_ + i) % 30 != 0) return;
	Vec3 p;
	if (wreck) {
		p = steerState_[t].globalPosition;
	} else {
		const Track& k = known[t];
		double age = time() - k.seen;
		p = Vec3{k.pos.x + k.vel.x * age, k.pos.y + k.vel.y * age, k.pos.z + k.vel.z * age};
	}
	const float gun = hulls_[s.hull].fightRange;  // what most of the guns reach, not the missiles
	b3Vec3 away = Sub(st.globalPosition, p);
	float d = b3Length(away);
	// Gun range counts to the target's centre; keep clear of its hull all the same.
	const double clear = 0.5 * (hulls_[ships_[t].hull].length + hulls_[s.hull].length) + 500.0;
	double standoff = std::max(0.8 * gun, clear);
	if (d < 1e-3f) away = b3Vec3{0, 0, 1}, d = 1;
	// A long run arrives on a flip-and-burn, stern first. So fly past the target, off to one side,
	// and brake beyond it: the braking burn then points the nose at the target.
	if (first) {
		s.flyPast = d > kFlyPastShare * standoff;
		s.passDir = b3MulSV(-1.0f / d, away);
	}
	Vec3 goal;
	if (s.flyPast) {
		b3Vec3 side = b3Cross(s.passDir, b3Vec3{0, 1, 0});
		if (b3Length(side) < 0.1f) side = b3Cross(s.passDir, b3Vec3{1, 0, 0});
		side = b3Normalize(side);
		goal = Add(p, b3Add(b3MulSV((float)standoff, s.passDir), b3MulSV((float)clear, side)));
	} else {
		goal = d <= standoff ? st.globalPosition : Add(p, b3MulSV((float)(standoff / d), away));
	}
	// Arrive at a speed the ship can shed within about a gun range and a half, so the run ends in a
	// fight and not in a flash past at kilometres a second. Far out, as fast as covers the distance
	// in five minutes.
	const float a = hulls_[s.hull].accel > 0 ? s.sys.thrust / std::max(s.mass, 1.0f) : 0.0f;
	const float arrive = std::max(2.0f * hulls_[s.hull].cruiseSpeed, std::sqrt(2.0f * 0.8f * a * 1.5f * (float)standoff));
	const float runSpeed = std::max(arrive, d / 300.0f);
	bool keep = s.playerOrder;
	setCourse(i, goal, runSpeed);
	s.playerOrder = keep;
}

void Battle::orderRam(int ship, int target, bool player) {
	if (ship < 0 || ship >= (int)ships_.size() || target < 0 || target >= (int)ships_.size() || ship == target) return;
	if (ships_[target].wrecked) return;
	Ship& s = ships_[ship];
	s.ramTarget = target;
	s.playerAim = -1;
	if (player) {
		clearCourseOrders(s);
		endJob(ship);
		s.playerOrder = true;
		s.hasTarget = false;
	}
}

int Battle::shipOfBody(BodyHandle body) const {
	for (int i = 0; i < (int)ships_.size(); ++i)
		if (!ships_[i].broken && B3_ID_EQUALS(ships_[i].body.id, body.id)) return i;
	return -1;
}

bool Battle::ramAim(int i, const BodyState& st, b3Vec3& desiredV, b3Vec3& faceDir) const {
	const Ship& s = ships_[i];
	const int t = s.ramTarget;
	if (t < 0 || t >= (int)ships_.size() || ships_[t].wrecked) return false;
	Vec3 pos;
	b3Vec3 vel;
	if (ships_[t].side == s.side) {
		pos = steerState_[t].globalPosition;
		vel = steerState_[t].linearVelocity;
	} else {
		const std::vector<Track>& known = knowledge(i);
		if (t >= (int)known.size() || !known[t].known) return false;
		const Track& k = known[t];
		double age = time() - k.seen;
		pos = Vec3{k.pos.x + k.vel.x * age, k.pos.y + k.vel.y * age, k.pos.z + k.vel.z * age};
		vel = k.vel;
	}
	// Full speed: the hull's combat speed, or faster if it is already going faster (no braking).
	const float speed = std::max({hulls_[s.hull].cruiseSpeed, b3Length(st.linearVelocity), 1.0f});
	b3Vec3 rel = Sub(pos, st.globalPosition);
	// Lead intercept: the time tau where the target's future position is speed * tau away.
	float tau = b3Length(rel) / speed;
	for (int it = 0; it < 4; ++it) tau = std::min(b3Length(b3MulAdd(rel, tau, vel)) / speed, 120.0f);
	b3Vec3 aim = b3MulAdd(rel, tau, vel);
	float len = b3Length(aim);
	if (len < 1e-3f) return true;
	faceDir = b3MulSV(1.0f / len, aim);
	desiredV = b3MulSV(speed, faceDir);
	return true;
}

b3Vec3 Battle::avoidance(int i, const BodyState& st, b3Vec3 desiredV, const FlightCaps& caps) const {
	const Ship& s = ships_[i];
	const HullDef& di = hulls_[s.hull];
	const float mi = di.mass, li = di.length;
	const float cruise = std::max(di.cruiseSpeed, 1.0f);
	b3Vec3 add = {0, 0, 0};
	// Newtonian traffic rule: a ship too fast to slide out of the way in time slows down instead,
	// so that it could still stop short of the conflict. Fast ships look far enough ahead for that.
	const float fast = b3Length(desiredV);
	const float lookAhead = std::min(600.0f, caps.tFlip + fast / std::max(caps.aFwd, 1e-3f));
	b3Vec3 limited = desiredV;
	auto brakeFor = [&](b3Vec3 r, float dist, float safe, b3Vec3 otherV) {
		b3Vec3 rhat = b3MulSV(1.0f / std::max(dist, 1e-3f), r);
		float mine = b3Dot(limited, rhat), theirs = b3Dot(otherV, rhat);
		float cap = theirs + caps.stopSpeed(std::max(0.0f, dist - safe));
		if (mine > cap && mine > cruise) limited = b3MulAdd(limited, std::max(cap, cruise) - mine, rhat);
	};
	for (int j = 0; j < (int)ships_.size(); ++j) {
		if (j == i || ships_[j].broken || j == s.ramTarget || j == s.towing || j == s.towedBy)
			continue;  // derelicts too, but not the one on our tow line
		const HullDef& dj = hulls_[ships_[j].hull];
		const BodyState& o = steerState_[j];
		b3Vec3 r = Sub(o.globalPosition, st.globalPosition);
		b3Vec3 vr = b3Sub(o.linearVelocity, desiredV);
		float safe = kSafeLengthShare * (li + dj.length) + kSafeMargin;
		float vr2 = b3Dot(vr, vr);
		float horizon = std::max(std::clamp(std::sqrt(vr2) / std::max(0.05f * cruise, 0.5f), 3.0f, 20.0f), lookAhead);
		float dist = b3Length(r);
		if (dist - safe > std::sqrt(vr2) * horizon) continue;  // cannot get close within the horizon
		float tc = vr2 > 1e-6f ? std::clamp(-b3Dot(r, vr) / vr2, 0.0f, horizon) : 0.0f;
		b3Vec3 c = b3MulAdd(r, tc, vr);  // where j is, relative to us, at closest approach
		float d = b3Length(c);
		if (d >= safe) continue;
		float wGive = ships_[j].ramTarget == i ? 1.0f : dj.mass / (mi + dj.mass);
		// Faster than combat speed, the dodge is all ours: slower ships cannot get out of the way.
		if (0.5f * caps.aSide * tc * tc < (safe - d) * (fast > cruise ? 1.0f : wGive)) brakeFor(r, dist, safe, o.linearVelocity);
		// Dodge across the closing line, never along it (that would only brake or speed up).
		b3Vec3 across = vr2 > 1e-6f ? b3MulAdd(c, -b3Dot(c, vr) / vr2, vr) : c;
		float da = b3Length(across);
		b3Vec3 away;
		if (da > 0.01f * safe) {
			away = b3MulSV(-1.0f / da, across);
		} else {  // dead centre: dodge perpendicular to the closing velocity. The two ships see
			      // opposite closing velocities, so this sends them opposite ways.
			b3Vec3 p = b3Cross(vr, b3Vec3{0, 1, 0});
			if (b3Length(p) < 1e-3f) p = b3Vec3{i < j ? 1.0f : -1.0f, 0, 0};
			away = b3Normalize(p);
		}
		// The smaller ship gives way; a ship being rammed tries to get out of the way entirely.
		float w = ships_[j].ramTarget == i ? 1.0f : dj.mass / (mi + dj.mass);
		float need = (safe - d) / std::max(tc, 0.5f);  // speed to open the gap in time
		add = b3MulAdd(add, std::min(need, cruise) * w, away);
	}
	// Asteroids: fixed, so the ship does all the giving way. (Paths already go around them; this
	// catches drift and ships with no course.)
	for (const AsteroidDef& rock : nav_.obstacles()) {
		b3Vec3 r = Sub(rock.center, st.globalPosition);
		b3Vec3 vr = b3Neg(desiredV);
		float safe = (float)rock.radius + kSafeLengthShare * li + kSafeMargin;
		float vr2 = b3Dot(vr, vr);
		float dist = b3Length(r);
		float horizon = std::max(std::clamp(std::sqrt(vr2) / std::max(0.05f * cruise, 0.5f), 3.0f, 20.0f), lookAhead);
		if (dist - safe > std::sqrt(vr2) * horizon) continue;
		float tc = vr2 > 1e-6f ? std::clamp(-b3Dot(r, vr) / vr2, 0.0f, horizon) : 0.0f;
		b3Vec3 c = b3MulAdd(r, tc, vr);
		float d = b3Length(c);
		if (d >= safe) continue;
		if (0.5f * caps.aSide * tc * tc < safe - d) brakeFor(r, dist, safe, b3Vec3{0, 0, 0});
		b3Vec3 across = vr2 > 1e-6f ? b3MulAdd(c, -b3Dot(c, vr) / vr2, vr) : c;
		float da = b3Length(across);
		b3Vec3 away = da > 0.01f * safe ? b3MulSV(-1.0f / da, across) : b3Normalize(b3Cross(vr2 > 1e-6f ? vr : r, b3Vec3{0, 1, 0.01f}));
		if (dist < safe) away = b3Add(away, b3MulSV(-1.0f / std::max(dist, 1.0f), r));  // already too close: back off too
		float need = (safe - d) / std::max(tc, 0.5f);
		add = b3MulAdd(add, std::min(need, cruise), away);
	}
	// Dodging never asks for more speed than the course already wanted (or combat speed).
	b3Vec3 v = b3Add(limited, add);
	float sp = b3Length(v), cap = std::max(cruise, b3Length(limited));
	if (sp > cap) v = b3MulSV(cap / sp, v);
	return v;
}

// A ship hits an asteroid: all the impact energy goes into the ship (the rock does not move).
void Battle::rockHit(int x, const PhysicsWorld::Hit& h, bool shipIsA) {
	Ship& s = ships_[x];
	if (s.broken) return;
	const HullDef& dx = hulls_[s.hull];
	double specific = 0.5 * (double)h.speed * h.speed;  // J/kg
	float dmg = (float)(dx.structureHP * specific / kCrushSpecific);
	if (dmg < 1.0f) return;
	Shot shot{dmg, kPenPerSqrtSpecific * (float)std::sqrt(specific)};
	b3Vec3 n = shipIsA ? h.normal : b3Neg(h.normal);  // from the ship toward the rock
	BodyState o = world_->state(s.body);
	Vec3 from = Add(h.point, b3MulSV(dx.length, n));
	b3Vec3 lo = b3InvRotateVector(o.rotation, Sub(from, o.globalPosition));
	b3Vec3 ld = b3InvRotateVector(o.rotation, b3Neg(n));
	HitReport r;
	if (RayHull(dx, lo, ld) >= 0) r = ResolveHit(dx, s.sys, lo, ld, shot);
	DamageStructure(dx, s.sys, std::max(0.0f, dmg - r.structureDamage), r);
	s.sys.Update(dx);
	if (r.shipDestroyed || r.shipBrokenUp) killed_.push_back(x);
	++totals_.impacts;
	events_.push_back(BattleEvent{BattleEvent::Impact, h.point, dx.length * 0.5f + std::sqrt(dmg) * 0.5f, x});
}

void Battle::impacts() {
	std::vector<PhysicsWorld::Hit> hits;
	world_->hits(kImpactMinSpeed, hits);
	if (hits.empty()) return;
	// One impact per pair per step (a compound hull can report several contacts at once).
	struct Pair {
		int a, b;
		PhysicsWorld::Hit hit;
	};
	std::vector<Pair> pairs;
	std::vector<int> rocked;
	for (const PhysicsWorld::Hit& h : hits) {
		int a = shipOfBody(h.a), b = shipOfBody(h.b);
		auto isRock = [&](BodyHandle body) {
			for (const BodyHandle& r : asteroidBodies_)
				if (B3_ID_EQUALS(r.id, body.id)) return true;
			return false;
		};
		if ((a >= 0) != (b >= 0) && (isRock(h.a) || isRock(h.b))) {  // a ship hit an asteroid
			int x = a >= 0 ? a : b;
			if (std::find(rocked.begin(), rocked.end(), x) == rocked.end()) {  // once per step
				rocked.push_back(x);
				rockHit(x, h, a >= 0);
			}
			continue;
		}
		if (a < 0 || b < 0) continue;  // debris and wreck contacts do no damage yet
		bool merged = false;
		for (Pair& p : pairs)
			if ((p.a == a && p.b == b) || (p.a == b && p.b == a)) {
				if (h.speed > p.hit.speed) p = Pair{a, b, h};
				merged = true;
				break;
			}
		if (!merged) pairs.push_back(Pair{a, b, h});
	}

	for (const Pair& p : pairs) {
		const PhysicsWorld::Hit& h = p.hit;
		const HullDef& da = hulls_[ships_[p.a].hull];
		const HullDef& db = hulls_[ships_[p.b].hull];
		const double ma = da.mass, mb = db.mass, v = h.speed;
		const double energy = 0.5 * (ma * mb / (ma + mb)) * v * v;
		bool damaged = false;
		float biggest = 0;
		for (int side = 0; side < 2; ++side) {
			const int x = side == 0 ? p.a : p.b;
			const HullDef& dx = side == 0 ? da : db;
			const HullDef& dy = side == 0 ? db : da;
			Ship& s = ships_[x];
			if (s.broken) continue;
			double share = dy.length / (dx.length + dy.length);  // the smaller ship takes more
			double specific = share * energy / dx.mass;
			float dmg = (float)(dx.structureHP * specific / kCrushSpecific);
			if (dmg < 1.0f) continue;
			Shot shot{dmg, kPenPerSqrtSpecific * (float)std::sqrt(specific)};
			// The normal points from a to b, so a is hit from +n travelling along -n, b the opposite.
			b3Vec3 n = side == 0 ? h.normal : b3Neg(h.normal);
			BodyState o = world_->state(s.body);
			Vec3 from = Add(h.point, b3MulSV(dx.length, n));
			b3Vec3 lo = b3InvRotateVector(o.rotation, Sub(from, o.globalPosition));
			b3Vec3 ld = b3InvRotateVector(o.rotation, b3Neg(n));
			if (RayHull(dx, lo, ld) < 0) {  // glancing contact on an edge: aim at the centre instead
				Vec3 com = world_->centerState(s.body).globalPosition;
				b3Vec3 toCom = Sub(com, from);
				if (b3Length(toCom) > 1e-3f) ld = b3InvRotateVector(o.rotation, b3Normalize(toCom));
			}
			HitReport r;
			if (RayHull(dx, lo, ld) >= 0) r = ResolveHit(dx, s.sys, lo, ld, shot);
			DamageStructure(dx, s.sys, std::max(0.0f, dmg - r.structureDamage), r);  // a crush: structure takes it all
			s.sys.Update(dx);
			if (r.shipDestroyed || r.shipBrokenUp) killed_.push_back(x);
			damaged = true;
			biggest = std::max(biggest, dmg);
		}
		if (damaged) {
			++totals_.impacts;
			float size = std::min(da.length, db.length) * 0.5f + std::sqrt(biggest) * 0.5f;
			events_.push_back(BattleEvent{BattleEvent::Impact, h.point, size, p.a});
		}
		for (int k = 0; k < 2; ++k) {
			Ship& s = ships_[k == 0 ? p.a : p.b];
			int other = k == 0 ? p.b : p.a;
			if (s.ramTarget == other) {
				++totals_.rams;
				s.ramTarget = -1;
				if (!s.hasTarget) s.playerOrder = false;
			}
		}
	}
}

}  // namespace usg
