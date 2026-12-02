// Battle combat: default fire control, kinetic rounds, and breaking destroyed ships into debris.
//
// Rounds are not physics bodies: each is a straight line (zero-g, no drag), tested once a tick
// against nearby hulls in the hull's own frame. A hit goes through the same armour and module
// path as everything else (ResolveHit). A ship whose structure reaches zero is removed from
// Box3D and replaced by wreck sections (one per hull box) and fragments, all of which go into the
// debris catalogue tagged with the ship they came from, so they can be found again later.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

namespace {
// Slew unit `dir` toward unit `want` by at most `step` rad (`step` 0: at once). True when it is
// within `tolerance` rad of it afterwards.
bool Train(b3Vec3& dir, b3Vec3 want, float step, float tolerance) {
	float c = std::clamp(b3Dot(dir, want), -1.0f, 1.0f);
	float angle = std::acos(c);
	if (step <= 0 || angle <= step) {
		dir = want;
		return true;
	}
	b3Vec3 axis = b3Cross(dir, want);
	if (b3Length(axis) < 1e-6f) axis = std::fabs(dir.x) < 0.9f ? b3Cross(dir, b3Vec3{1, 0, 0}) : b3Cross(dir, b3Vec3{0, 1, 0});
	dir = b3Normalize(b3RotateVector(b3MakeQuatFromAxisAngle(b3Normalize(axis), step), dir));
	return angle - step <= tolerance;
}
}  // namespace

namespace {

constexpr double kGridCell = 1000.0;  // m, broadphase for rounds against ships
constexpr int kRetargetEvery = 15;    // ticks

uint64_t CellKey(int64_t x, int64_t y, int64_t z) {
	return ((uint64_t)(x & 0x1fffff) << 42) | ((uint64_t)(y & 0x1fffff) << 21) | (uint64_t)(z & 0x1fffff);
}

int64_t CellOf(double v) { return (int64_t)std::floor(v / kGridCell); }

b3Vec3 Sub(const Vec3& a, const Vec3& b) { return b3Vec3{(float)(a.x - b.x), (float)(a.y - b.y), (float)(a.z - b.z)}; }

Vec3 Add(const Vec3& a, b3Vec3 d) { return Vec3{a.x + d.x, a.y + d.y, a.z + d.z}; }

}  // namespace

double Battle::random(double lo, double hi) {
	uint64_t z = (rng_ += 0x9e3779b97f4a7c15ull);
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
	z ^= z >> 31;
	return lo + (hi - lo) * (double)(z >> 11) * (1.0 / 9007199254740992.0);
}

void Battle::fireControl() {
	const int n = (int)ships_.size();
	std::vector<BodyState> origin(n), center(n);
	std::vector<char> alive(n);
	for (int i = 0; i < n; ++i) {
		alive[i] = !ships_[i].wrecked && !ships_[i].sys.destroyed;
		if (!ships_[i].broken) {
			origin[i] = world_->state(ships_[i].body);
			center[i] = world_->centerState(ships_[i].body);
		}
	}
	for (int i = 0; i < n; ++i) {
		Ship& s = ships_[i];
		if (!alive[i] || s.sys.gunsReady == 0 || (!s.fireAtWill && s.playerAim < 0) || s.holdFire || s.cruise != Cruise::Off) continue;
		const HullDef& def = hulls_[s.hull];
		float maxRange = 0;
		for (const ModuleDef& m : def.modules)
			if (m.type == ModuleType::Gun) maxRange = std::max(maxRange, m.range);

		// Nearest living enemy in range, re-picked every so often (staggered by ship).
		const std::vector<Track>& seen = knowledge(i);  // own sensors, or the fleet's over uplink
		auto visible = [&](int j) {
			return j >= 0 && j < (int)seen.size() && seen[j].fresh && alive[j] && ships_[j].cruise != Cruise::Cruising;
		};
		// An attack order on a derelict: wrecks are not tracked, the guns go by its body.
		auto wreckTarget = [&](int j) { return j >= 0 && j < n && j == s.playerAim && ships_[j].derelict; };
		bool lost = !visible(s.aim) && !wreckTarget(s.aim);
		if (lost || (int)(tick_ % kRetargetEvery) == i % kRetargetEvery) {
			s.aim = -1;
			double best = (double)maxRange * maxRange;
			for (int j = 0; j < n; ++j) {
				if (!visible(j) || ships_[j].side == s.side) continue;
				b3Vec3 d = Sub(center[j].globalPosition, center[i].globalPosition);
				double d2 = (double)b3Dot(d, d);
				if (d2 < best) {
					best = d2;
					s.aim = j;
				}
			}
		}
		// A script's chosen target wins while it lives.
		if (visible(s.scriptAim) && ships_[s.scriptAim].side != s.side) s.aim = s.scriptAim;
		if (visible(s.playerAim) || wreckTarget(s.playerAim)) s.aim = s.playerAim;  // the player's attack order wins
		if (s.aim < 0) continue;
		// Aim where the track says the target is: a rough track (heat or EM only, far away) misses.
		BodyState tgt = center[s.aim];
		if (visible(s.aim)) {  // a derelict on an attack order is not tracked: the guns go by its body
			const Track& k = seen[s.aim];
			const double age = time() - k.seen;
			tgt.globalPosition = Vec3{k.pos.x + k.vel.x * age, k.pos.y + k.vel.y * age, k.pos.z + k.vel.z * age};
			tgt.linearVelocity = k.vel;
		}

		for (size_t m = 0; m < def.modules.size(); ++m) {
			const ModuleDef& g = def.modules[m];
			if (g.type != ModuleType::Gun) continue;
			float eff = HealthFactor(s.sys.hp[m], g.hp) * s.sys.powerFraction[m];
			if (eff <= 0) continue;
			s.cooldown[m] -= kDt * eff;  // degraded or under-powered guns fire slower

			Vec3 muzzle = Add(origin[i].globalPosition, b3RotateVector(origin[i].rotation, g.center));
			b3Vec3 d = Sub(tgt.globalPosition, muzzle);
			b3Vec3 vrel = b3Sub(tgt.linearVelocity, center[i].linearVelocity);
			float range = b3Length(d);
			// The mount slews toward the target even out of range or reloading. Big guns are slow,
			// so a ship coming in from where they are not pointing gets time to shoot first.
			const bool trained = Train(s.gunDir[m], b3InvRotateVector(origin[i].rotation, b3MulSV(1.0f / std::max(range, 1e-3f), d)),
									   g.traverse * kDt * eff, std::max(g.spread * 4.0f, 0.01f));
			if (range > g.range) {
				s.cooldown[m] = 0;  // ready the moment something comes in range
				continue;
			}
			if (!trained) s.cooldown[m] = std::max(s.cooldown[m], 0.0f);  // loaded, waiting to bear
			if (s.cooldown[m] > 0 || !trained) continue;
			// Lead: smallest t > 0 with |d + vrel t| = muzzleVelocity t.
			float a = b3Dot(vrel, vrel) - g.muzzleVelocity * g.muzzleVelocity;
			float b = 2.0f * b3Dot(d, vrel), c = b3Dot(d, d);
			float t = range / g.muzzleVelocity;
			float disc = b * b - 4 * a * c;
			if (std::fabs(a) > 1e-3f && disc >= 0) {
				float sq = std::sqrt(disc);
				float t1 = (-b - sq) / (2 * a), t2 = (-b + sq) / (2 * a);
				float tt = std::min(t1 > 0 ? t1 : INFINITY, t2 > 0 ? t2 : INFINITY);
				if (tt < INFINITY) t = tt;
			}
			b3Vec3 aimDir = b3Normalize(b3MulAdd(d, t, vrel));
			// Spread: uniform in a cone of half-angle g.spread.
			b3Vec3 any = std::fabs(aimDir.x) < 0.9f ? b3Vec3{1, 0, 0} : b3Vec3{0, 1, 0};
			b3Vec3 u = b3Normalize(b3Cross(aimDir, any)), w = b3Cross(aimDir, u);
			float r = g.spread * (float)std::sqrt(random(0, 1)), th = (float)random(0, 2 * B3_PI);
			b3Vec3 dir = b3Normalize(b3Add(aimDir, b3Add(b3MulSV(r * std::cos(th), u), b3MulSV(r * std::sin(th), w))));

			Projectile p;
			p.pos = muzzle;
			p.vel = b3MulAdd(center[i].linearVelocity, g.muzzleVelocity, dir);
			p.damage = g.damage;
			p.penetration = g.penetration;
			p.shooter = i;
			p.side = s.side;
			p.expires = tick_ + (uint64_t)(g.range / g.muzzleVelocity / kDt) + 1;
			projectiles_.push_back(p);
			++totals_.roundsFired;
			s.cooldown[m] += 1.0f / g.rate;
		}
	}
}

void Battle::advanceProjectiles() {
	const int n = (int)ships_.size();
	// Broadphase: each ship goes into every cell its padded bounding sphere touches.
	std::vector<std::pair<uint64_t, int>> cells;
	std::vector<BodyState> origin(n), center(n);
	float maxStep = 0;
	for (const Projectile& p : projectiles_) maxStep = std::max(maxStep, b3Length(p.vel) * kDt);
	for (int i = 0; i < n; ++i) {
		if (ships_[i].broken) continue;  // rounds still hit derelicts
		origin[i] = world_->state(ships_[i].body);
		center[i] = world_->centerState(ships_[i].body);
		const HullDef& def = hulls_[ships_[i].hull];
		double r = def.length * 0.6 + maxStep + b3Length(center[i].linearVelocity) * kDt;
		const Vec3& c = center[i].globalPosition;
		for (int64_t x = CellOf(c.x - r); x <= CellOf(c.x + r); ++x)
			for (int64_t y = CellOf(c.y - r); y <= CellOf(c.y + r); ++y)
				for (int64_t z = CellOf(c.z - r); z <= CellOf(c.z + r); ++z) cells.push_back({CellKey(x, y, z), i});
	}
	std::sort(cells.begin(), cells.end());

	size_t keep = 0;
	for (size_t k = 0; k < projectiles_.size(); ++k) {
		Projectile p = projectiles_[k];
		uint64_t key = CellKey(CellOf(p.pos.x), CellOf(p.pos.y), CellOf(p.pos.z));
		auto it = std::lower_bound(cells.begin(), cells.end(), std::make_pair(key, -1));
		int hitShip = -1;
		float hitT = INFINITY;
		b3Vec3 hitO{}, hitD{};
		for (; it != cells.end() && it->first == key; ++it) {
			int j = it->second;
			if (j == p.shooter || ships_[j].cruise == Cruise::Cruising) continue;
			// Segment in the ship's frame, relative to the ship's motion over this tick.
			b3Vec3 vrel = b3Sub(p.vel, center[j].linearVelocity);
			float len = b3Length(vrel) * kDt;
			if (len <= 0) continue;
			Vec3 shipStart = Add(origin[j].globalPosition, b3MulSV(-kDt, center[j].linearVelocity));
			b3Vec3 o = b3InvRotateVector(origin[j].rotation, Sub(p.pos, shipStart));
			b3Vec3 d = b3InvRotateVector(origin[j].rotation, b3MulSV(1.0f / (len / kDt), vrel));
			float t = RayHull(hulls_[ships_[j].hull], o, d);
			if (t >= 0 && t <= len && t < hitT) {
				hitT = t;
				hitShip = j;
				hitO = o;
				hitD = d;
			}
		}
		if (hitShip >= 0) {
			Ship& s = ships_[hitShip];
			HitReport h = ResolveHit(hulls_[s.hull], s.sys, hitO, hitD, Shot{p.damage, p.penetration});
			++totals_.hits;
			if (h.penetrated) ++totals_.penetrations;
			Vec3 at = Add(origin[hitShip].globalPosition, b3RotateVector(origin[hitShip].rotation, b3MulAdd(hitO, hitT, hitD)));
			events_.push_back(BattleEvent{h.penetrated ? BattleEvent::Penetration : BattleEvent::Bounce, at,
										  std::sqrt(p.damage) * 0.6f, hitShip});
			if (h.shipDestroyed || h.shipBrokenUp) killed_.push_back(hitShip);
			continue;  // round spent
		}
		p.pos = Add(p.pos, b3MulSV(kDt, p.vel));
		if (tick_ >= p.expires) continue;
		projectiles_[keep++] = p;
	}
	projectiles_.resize(keep);

	settleKills();
}

void Battle::breakUp(int i) {
	Ship& s = ships_[i];
	if (s.broken) return;
	const HullDef& def = hulls_[s.hull];
	const double now = time();
	const bool wasDerelict = s.derelict;
	BodyState o = world_->state(s.body), c = world_->centerState(s.body);
	s.last = ShipView{o.globalPosition, o.rotation, c.linearVelocity};
	b3Vec3 spin = c.angularVelocity;
	int pieces = 0;

	auto record = [&](Vec3 pos, b3Vec3 vel, b3Quat q, b3Vec3 w, float radius, uint16_t shape) {
		DebrisRecord r{};
		r.t0 = now;
		r.x0[0] = pos.x;
		r.x0[1] = pos.y;
		r.x0[2] = pos.z;
		r.v[0] = vel.x;
		r.v[1] = vel.y;
		r.v[2] = vel.z;
		r.q0[0] = q.v.x;
		r.q0[1] = q.v.y;
		r.q0[2] = q.v.z;
		r.q0[3] = q.s;
		r.w[0] = w.x;
		r.w[1] = w.y;
		r.w[2] = w.z;
		r.radius = radius;
		r.shape = shape;
		r.sourceShip = (uint32_t)i;
		++pieces;
		return debris_->add(r);
	};
	std::vector<uint32_t> sections;
	auto outward = [&](b3Vec3 fromCom) {
		float l = b3Length(fromCom);
		if (l > 1e-3f) return b3MulSV(1.0f / l, fromCom);
		return b3Normalize(b3Vec3{(float)random(-1, 1), (float)random(-1, 1), (float)random(-1, 1)});
	};
	b3Vec3 com = def.centerOfMass;

	// Tier A: wreck sections, one per hull box, drifting apart slowly.
	for (size_t k = 0; k < def.boxes.size(); ++k) {
		const HullBox& b = def.boxes[k];
		b3Vec3 rel = b3RotateVector(o.rotation, b3Sub(b.center, com));
		Vec3 pos = Add(c.globalPosition, rel);
		b3Vec3 vel = b3Add(c.linearVelocity, b3Cross(spin, rel));
		vel = b3MulAdd(vel, (float)random(1.0, 4.0), outward(rel));
		b3Vec3 w = b3Add(spin, b3Vec3{(float)random(-0.05, 0.05), (float)random(-0.05, 0.05), (float)random(-0.05, 0.05)});
		sections.push_back(record(pos, vel, o.rotation, w, b3Length(b.half), sectionShapes_[s.hull][k]));
	}
	addSalvage(i, sections);
	// Tier B: fragments thrown out of the hull volume.
	int fragments = std::clamp((int)(def.length / 5.0f), 6, 80);
	int maxShape = def.length < 30 ? 2 : def.length < 200 ? 4 : rockShapes_;
	for (int f = 0; f < fragments; ++f) {
		const HullBox& b = def.boxes[(size_t)(random(0, 1) * def.boxes.size()) % def.boxes.size()];
		b3Vec3 local = {b.center.x + b.half.x * (float)random(-1, 1), b.center.y + b.half.y * (float)random(-1, 1),
						b.center.z + b.half.z * (float)random(-1, 1)};
		b3Vec3 rel = b3RotateVector(o.rotation, b3Sub(local, com));
		Vec3 pos = Add(c.globalPosition, rel);
		b3Vec3 vel = b3MulAdd(b3Add(c.linearVelocity, b3Cross(spin, rel)), (float)random(5.0, 35.0), outward(rel));
		b3Vec3 w = {(float)random(-1, 1), (float)random(-1, 1), (float)random(-1, 1)};
		uint16_t shape = (uint16_t)((uint64_t)(random(0, 1) * maxShape) % (uint64_t)maxShape);
		record(pos, vel, o.rotation, w, shapeHalf_[shape].x, shape);
	}

	endJob(i);
	releaseTow(i);
	s.yardWork = YardWork::None;
	world_->destroy(s.body);
	s.body = BodyHandle{};
	s.wrecked = true;
	s.broken = true;
	s.derelict = false;
	s.sys.destroyed = true;
	s.sys.Update(def);
	s.hasTarget = false;
	s.path.clear();
	totals_.crewLost += s.crew;  // nobody gets off a ship that falls apart
	s.crew = 0;
	totals_.brokenUp++;
	totals_.wreckPieces += pieces;
	if (!wasDerelict) {  // overkill: disabled and broken up in one
		totals_.shipsDestroyed++;
		events_.push_back(BattleEvent{BattleEvent::Destroyed, c.globalPosition, def.length, i});
	}
	events_.push_back(BattleEvent{BattleEvent::BrokenUp, c.globalPosition, def.length, i});
}

}  // namespace usg
