// Battle evasion (docs/weapons.md): threat warnings and jinking.
//
// Hits are never dice rolls: rounds, slugs and missiles fly real paths. Evasion is a steering term,
// so how well a ship dodges comes from its own thrust: a fighter jinks out of a missile's reach or a
// slug's path, a capital ship barely shifts. Everything here is deterministic (no RNG draws: the jink
// direction comes from a hash of the ship and the jink period).
#include <cmath>

#include "usg/battle.h"

namespace usg {

namespace {

constexpr double kUnderFire = 4.0;   // s after a hit that a ship keeps jinking
constexpr float kJinkShare = 0.5f;   // of cruise speed, the sideways speed a jink asks for

b3Vec3 Sub(const Vec3& a, const Vec3& b) { return b3Vec3{(float)(a.x - b.x), (float)(a.y - b.y), (float)(a.z - b.z)}; }

uint64_t Mix(uint64_t z) {
	z += 0x9e3779b97f4a7c15ull;
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
	return z ^ (z >> 31);
}

// A unit vector perpendicular to unit `axis`, turned by angle `a`.
b3Vec3 Perpendicular(b3Vec3 axis, float a) {
	b3Vec3 any = std::fabs(axis.x) < 0.9f ? b3Vec3{1, 0, 0} : b3Vec3{0, 1, 0};
	b3Vec3 u = b3Normalize(b3Cross(axis, any)), w = b3Cross(axis, u);
	return b3Add(b3MulSV(std::cos(a), u), b3MulSV(std::sin(a), w));
}

}  // namespace

void Battle::threats(int ship, std::vector<Threat>& out) const {
	out.clear();
	if (ship < 0 || ship >= (int)ships_.size() || ships_[ship].wrecked) return;
	const Ship& s = ships_[ship];
	BodyState c = world_->centerState(s.body);
	for (const Missile& m : missiles_) {
		if (m.dead || m.target != ship || !missileSeen(ship, m)) continue;
		b3Vec3 r = Sub(c.globalPosition, m.pos), v = b3Sub(m.vel, c.linearVelocity);
		double dist = b3Length(r);
		if (dist > kThreatRange) continue;
		double vv = std::max((double)b3Dot(v, v), 1e-6), t = std::max(0.0, (double)b3Dot(r, v) / vv);
		out.push_back(Threat{0, m.nuclear, m.pos, m.vel, dist, t, b3Length(b3MulSub(r, (float)t, v))});
	}
	const double reach = 0.5 * hulls_[s.hull].length + kSlugMargin;
	for (const Projectile& p : projectiles_) {
		if (p.kind != WeaponKind::MassDriver || p.side == s.side) continue;
		b3Vec3 r = Sub(c.globalPosition, p.pos), v = b3Sub(p.vel, c.linearVelocity);
		double vv = std::max((double)b3Dot(v, v), 1e-6), t = (double)b3Dot(r, v) / vv;
		if (t <= 0 || t > kSlugWarning) continue;
		double miss = b3Length(b3MulSub(r, (float)t, v));
		if (miss > reach || !pointSensed(ship, p.pos, kSlugLength, kSlugHeat)) continue;
		out.push_back(Threat{1, false, p.pos, p.vel, (double)b3Length(r), t, miss});
	}
	// Enemy lidar on us: a laser is locking on. We hear it on EM, so we know roughly from where.
	const std::vector<Track>& known = knowledge(ship);
	for (int k = 0; k < (int)ships_.size(); ++k) {
		if (ships_[k].side == s.side || ships_[k].wrecked || !locked(k, ship) || k >= (int)known.size() || !known[k].known) continue;
		const Track& tr = known[k];
		b3Vec3 r = Sub(c.globalPosition, tr.pos);
		out.push_back(Threat{2, false, tr.pos, tr.vel, (double)b3Length(r), 0.0, 0.0});
	}
}

bool Battle::evasion(int i, const BodyState& st, b3Vec3& jink, bool& incoming) {
	const Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	const double now = time();
	std::vector<Threat> seen;
	threats(i, seen);
	const float speed = kJinkShare * def.cruiseSpeed;
	// A slug on a line through us: get off the line, the shortest way.
	const Threat* slug = nullptr;
	for (const Threat& t : seen)
		if (t.kind == 1 && (!slug || t.eta < slug->eta)) slug = &t;
	incoming = slug != nullptr;
	for (const Threat& t : seen) incoming = incoming || t.kind == 0;
	if (slug) {
		b3Vec3 r = Sub(st.globalPosition, slug->pos), v = b3Sub(slug->vel, st.linearVelocity);
		float vl = b3Length(v);
		b3Vec3 dir = vl > 1e-3f ? b3MulSV(1.0f / vl, v) : b3Vec3{0, 0, 1};
		b3Vec3 off = b3MulSub(r, b3Dot(r, dir), dir);  // from the slug's line to us
		float ol = b3Length(off);
		b3Vec3 away = ol > 1.0f ? b3MulSV(1.0f / ol, off) : Perpendicular(dir, (float)(Mix((uint64_t)i) % 6283) * 0.001f);
		jink = b3MulSV(def.cruiseSpeed, away);  // all it has
		return true;
	}
	// A missile coming, a laser locking on, or being hit: jink across the line of fire, changing
	// every few seconds (a fast-crossing target takes a laser longer to lock).
	const Threat* missile = nullptr;
	for (const Threat& t : seen)
		if ((t.kind == 0 || t.kind == 2) && (!missile || t.dist < missile->dist)) missile = &t;
	if (!missile && now - s.hitAt > kUnderFire) return false;
	b3Vec3 axis = missile ? Sub(st.globalPosition, missile->pos) : b3RotateVector(st.rotation, b3Vec3{0, 0, 1});
	float al = b3Length(axis);
	axis = al > 1e-3f ? b3MulSV(1.0f / al, axis) : b3Vec3{0, 0, 1};
	uint64_t period = (uint64_t)(now / kJinkPeriod);
	float angle = (float)(Mix(((uint64_t)i << 32) ^ period) % 6283) * 0.001f;
	jink = b3MulSV(speed, Perpendicular(axis, angle));
	return true;
}

}  // namespace usg
