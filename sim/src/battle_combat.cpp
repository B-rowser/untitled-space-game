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
// within `tolerance` rad of it afterwards. A mount stops at the edge of its firing arc and waits
// there, off target, until the hull or the target moves.
bool Train(b3Vec3& dir, b3Vec3 want, const ModuleDef& g, float step, float tolerance) {
	bool inArc = true;
	if (g.arc < 3.14f) {
		const float off = std::acos(std::clamp(b3Dot(g.facing, want), -1.0f, 1.0f));
		if (off > g.arc) {
			inArc = false;
			b3Vec3 axis = b3Cross(g.facing, want);
			if (b3Length(axis) < 1e-4f) axis = std::fabs(g.facing.y) < 0.9f ? b3Cross(g.facing, b3Vec3{0, 1, 0}) : b3Cross(g.facing, b3Vec3{0, 0, 1});
			want = b3Normalize(b3RotateVector(b3MakeQuatFromAxisAngle(b3Normalize(axis), g.arc), g.facing));
		}
	}
	float c = std::clamp(b3Dot(dir, want), -1.0f, 1.0f);
	float angle = std::acos(c);
	if (step <= 0 || angle <= step) {
		dir = want;
		return inArc;
	}
	b3Vec3 axis = b3Cross(dir, want);
	if (b3Length(axis) < 1e-6f) axis = std::fabs(dir.x) < 0.9f ? b3Cross(dir, b3Vec3{1, 0, 0}) : b3Cross(dir, b3Vec3{0, 1, 0});
	b3Vec3 next = b3Normalize(b3RotateVector(b3MakeQuatFromAxisAngle(b3Normalize(axis), step), dir));
	if (g.arc < 3.14f && b3Dot(g.facing, next) < std::cos(g.arc) - 1e-4f) {
		// The short way is through the ship: swing round the mount's axis instead, the way the target is.
		const b3Vec3 a = b3MulAdd(dir, -b3Dot(dir, g.facing), g.facing), b = b3MulAdd(want, -b3Dot(want, g.facing), g.facing);
		const float way = b3Dot(b3Cross(a, b), g.facing) < 0 ? -1.0f : 1.0f;
		next = b3Normalize(b3RotateVector(b3MakeQuatFromAxisAngle(g.facing, way * step / std::max(b3Length(a), 0.1f)), dir));
	}
	dir = next;
	return inArc && angle - step <= tolerance;
}
}  // namespace

namespace {

constexpr double kGridCell = 1000.0;  // m, broadphase for rounds against ships
constexpr int kRetargetEvery = 15;    // ticks
constexpr double kDefenceReach = 6000;  // m: no point-defence or EM mount reaches farther
constexpr float kPdTargetLength = 30;  // m: point defence goes for craft this small first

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
		if (!alive[i] || s.activity != Activity::Hot || s.sys.gunsReady == 0 || (!s.fireAtWill && s.playerAim < 0) || s.holdFire ||
			s.cruise != Cruise::Off)
			continue;
		const HullDef& def = hulls_[s.hull];
		float maxRange = 0;
		for (const ModuleDef& m : def.modules)
			if (m.type == ModuleType::Gun) maxRange = std::max(maxRange, m.range);

		// Nearest living enemy in range, re-picked every so often (staggered by ship).
		const std::vector<Track>& seen = knowledge(i);  // own sensors, or the fleet's over uplink
		auto visible = [&](int j) {
			return j >= 0 && j < (int)seen.size() && seen[j].fresh && alive[j];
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
		// Aim where the track says a target is: a rough track (heat or EM only, far away) misses. A
		// derelict on an attack order is not tracked: the guns go by its body.
		auto aimState = [&](int j) {
			BodyState t = center[j];
			if (visible(j)) {
				const Track& k = seen[j];
				const double age = time() - k.seen;
				t.globalPosition = Vec3{k.pos.x + k.vel.x * age, k.pos.y + k.vel.y * age, k.pos.z + k.vel.z * age};
				t.linearVelocity = k.vel;
			}
			return t;
		};
		// With no ship to shoot at, only point defence and EM matter, and only with missiles close.
		if (s.aim < 0 && (missiles_.empty() || nearestMissile(i, center[i].globalPosition, kDefenceReach) < 0)) continue;
		s.lastCombat = time();  // an enemy in reach: still in combat, even with empty magazines
		// Point defence prefers small craft (missiles come in step 2): the nearest fighter-sized
		// enemy in its reach, else the ship's target.
		int pdTarget = -1;
		{
			double best = INFINITY;
			for (int j = 0; j < n; ++j) {
				if (!visible(j) || ships_[j].side == s.side || hulls_[ships_[j].hull].length > kPdTargetLength) continue;
				b3Vec3 d = Sub(center[j].globalPosition, center[i].globalPosition);
				double d2 = (double)b3Dot(d, d);
				if (d2 < best) {
					best = d2;
					pdTarget = j;
				}
			}
		}

		for (size_t m = 0; m < def.modules.size(); ++m) {
			const ModuleDef& g = def.modules[m];
			if (g.type != ModuleType::Gun) continue;
			float eff = HealthFactor(s.sys.hp[m], g.hp) * s.sys.powerFraction[m];
			if (eff <= 0) continue;
			s.cooldown[m] -= kDt * eff;  // degraded or under-powered guns fire slower

			int target = s.aim;
			Vec3 muzzle = Add(origin[i].globalPosition, b3RotateVector(origin[i].rotation, g.center));
			const Family fam0 = WeaponFamily(g.kind);
			const bool armed0 = s.sys.ammo[fam0] < 0 || s.sys.ammo[fam0] >= g.ammo;
			if (g.kind == WeaponKind::Missile) {
				// Launchers fire on their own at the ship's target in range (vertical tubes: no
				// training), but not at one the seeker could only pick up at the last moment (a
				// small, cold ship). Nuclear warheads only go on an order (launchNuke).
				if (target < 0 || s.cooldown[m] > 0 || !armed0 || seekerReach(target) < kSeekerMinLock) continue;
				if (b3Length(Sub(center[target].globalPosition, muzzle)) > g.range) {
					s.cooldown[m] = 0;
					continue;
				}
				launch(i, (int)m, target, false, origin[i], center[i]);
				if (s.sys.ammo[fam0] >= 0) s.sys.ammo[fam0] -= g.ammo;
				s.cooldown[m] += 1.0f / g.rate;
				continue;
			}
			if (g.kind == WeaponKind::Em) {
				// EM defence: a pulse that hits every enemy missile within its range of the ship.
				int mk = nearestMissile(i, center[i].globalPosition, g.range);
				if (mk < 0) {
					s.cooldown[m] = std::max(s.cooldown[m], 0.0f);
					continue;
				}
				if (s.cooldown[m] > 0 || !armed0) continue;
				for (Missile& mi : missiles_) {
					if (mi.dead || mi.side == s.side || b3Length(Sub(mi.pos, center[i].globalPosition)) > g.range) continue;
					mi.hp -= g.damage;
					if (mi.hp <= 0) {
						mi.dead = true;
						++totals_.missilesPulsed;
						events_.push_back(BattleEvent{BattleEvent::Intercept, mi.pos, 8.0f, i});
					}
				}
				events_.push_back(BattleEvent{BattleEvent::EmPulse, center[i].globalPosition, g.range, i});
				if (s.sys.ammo[fam0] >= 0) s.sys.ammo[fam0] -= g.ammo;
				s.cooldown[m] += 1.0f / g.rate;
				s.lastCombat = time();
				continue;
			}
			if (g.kind == WeaponKind::PointDefence) {
				// Missiles first: lead the nearest one in reach and fire at it.
				int mk = nearestMissile(i, muzzle, g.range);
				if (mk >= 0) {
					const Missile& mi = missiles_[mk];
					b3Vec3 d = Sub(mi.pos, muzzle);
					b3Vec3 vrel = b3Sub(mi.vel, center[i].linearVelocity);
					float range = b3Length(d);
					bool trained = Train(s.gunDir[m], b3InvRotateVector(origin[i].rotation, b3MulSV(1.0f / std::max(range, 1e-3f), d)),
										 g, g.traverse * kDt * eff, std::max(g.spread * 4.0f, 0.01f));
					if (!trained) s.cooldown[m] = std::max(s.cooldown[m], 0.0f);
					if (s.cooldown[m] > 0 || !trained || !armed0) continue;
					float t = range / g.muzzleVelocity;
					for (int it = 0; it < 2; ++it) t = b3Length(b3MulAdd(d, t, vrel)) / g.muzzleVelocity;
					b3Vec3 dir = Jitter(b3Normalize(b3MulAdd(d, t, vrel)), g.spread);
					Projectile p;
					p.pos = muzzle;
					p.vel = b3MulAdd(center[i].linearVelocity, g.muzzleVelocity, dir);
					p.damage = g.damage;
					p.penetration = g.penetration;
					p.kind = g.kind;
					p.shooter = i;
					p.side = s.side;
					p.expires = tick_ + (uint64_t)(g.range / g.muzzleVelocity / kDt) + 1;
					projectiles_.push_back(p);
					++totals_.roundsFired;
					if (s.sys.ammo[fam0] >= 0) s.sys.ammo[fam0] -= g.ammo;
					s.cooldown[m] += 1.0f / g.rate;
					s.lastCombat = time();
					continue;
				}
			}
			if (g.kind == WeaponKind::PointDefence && pdTarget >= 0) {
				b3Vec3 dp = Sub(center[pdTarget].globalPosition, muzzle);
				if (b3Length(dp) <= g.range || target < 0) target = pdTarget;
			}
			if (target < 0) continue;
			const BodyState tgt = aimState(target);
			const bool laser = g.kind == WeaponKind::Laser, rail = g.kind == WeaponKind::Railgun;
			Vec3 aimAt = tgt.globalPosition;
			if ((laser || rail) && s.targetModule != ModuleType::Count) {  // the module's offset, on the track's estimate
				Vec3 mp = modulePoint(target, s.targetModule, muzzle, origin[target]);
				const Vec3& c = center[target].globalPosition;
				aimAt = Vec3{aimAt.x + mp.x - c.x, aimAt.y + mp.y - c.y, aimAt.z + mp.z - c.z};
			}
			b3Vec3 d = Sub(aimAt, muzzle);
			b3Vec3 vrel = b3Sub(tgt.linearVelocity, center[i].linearVelocity);
			float range = b3Length(d);
			// The mount slews toward the target even out of range or reloading. Big guns are slow,
			// so a ship coming in from where they are not pointing gets time to shoot first.
			const bool trained = Train(s.gunDir[m], b3InvRotateVector(origin[i].rotation, b3MulSV(1.0f / std::max(range, 1e-3f), d)),
									   g, g.traverse * kDt * eff, std::max(g.spread * 4.0f, 0.01f));
			if ((laser || rail) && s.lockTarget[m] != target) {
				s.lockTarget[m] = target;
				s.lock[m] = 0;
			}
			if (range > g.range) {
				s.cooldown[m] = 0;  // ready the moment something comes in range
				if (laser || rail) s.lock[m] = 0;
				continue;
			}
			if (!trained) s.cooldown[m] = std::max(s.cooldown[m], 0.0f);  // loaded, waiting to bear
			const Family fam = WeaponFamily(g.kind);
			const bool armed = s.sys.ammo[fam] < 0 || s.sys.ammo[fam] >= g.ammo;

			if (laser) {
				// Lock-on: builds while the ship's lidar paints the target (a laser mount is a lidar
				// of its own range) and the mount bears on it in clear line of sight; it takes
				// longer the faster the target crosses the mount's view.
				float w = b3Length(b3Cross(d, vrel)) / std::max(range * range, 1.0f);  // rad/s
				float need = g.lockTime * (1.0f + w / (float)kLockRate);
				bool clear = trained && locked(i, target) && !occluded(muzzle, tgt.globalPosition);
				s.lock[m] = clear ? std::min(s.lock[m] + kDt * eff, need) : std::max(0.0f, s.lock[m] - kDt);
				if (s.lock[m] < need || s.cooldown[m] > 0 || !armed) continue;
				fireBeam(i, (int)m, target, muzzle, d, origin);
				if (s.sys.ammo[fam] >= 0) s.sys.ammo[fam] -= g.ammo;
				s.cooldown[m] += 1.0f / g.rate;
				s.lastCombat = time();
				continue;
			}
			if (rail) {
				// Charge-up: only once loaded, on target and armed; a target lost or out of the sights
				// drains it. The round leaves at the end of the charge, led on where the target is then.
				if (s.cooldown[m] > 0 || !armed) continue;
				s.lock[m] = trained ? s.lock[m] + kDt * eff : std::max(0.0f, s.lock[m] - kDt);
				if (s.lock[m] < g.charge) continue;
				s.lock[m] = 0;
			}
			if (s.cooldown[m] > 0 || !trained || !armed) continue;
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
			b3Vec3 dir = Jitter(b3Normalize(b3MulAdd(d, t, vrel)), g.spread);

			Projectile p;
			p.pos = muzzle;
			p.vel = b3MulAdd(center[i].linearVelocity, g.muzzleVelocity, dir);
			p.damage = g.damage;
			p.penetration = g.penetration;
			p.kind = g.kind;
			p.splash = g.splash;
			p.shooter = i;
			p.side = s.side;
			p.expires = tick_ + (uint64_t)(g.range / g.muzzleVelocity / kDt) + 1;
			projectiles_.push_back(p);
			++totals_.roundsFired;
			if (s.sys.ammo[fam] >= 0) s.sys.ammo[fam] -= g.ammo;
			s.cooldown[m] += 1.0f / g.rate;
			s.lastCombat = time();
		}
	}
}

// The nearest working module of `type` on ship `j` to `from`, in world space (its centre if none).
Vec3 Battle::modulePoint(int j, ModuleType type, const Vec3& from, const BodyState& o) const {
	const Ship& t = ships_[j];
	const HullDef& def = hulls_[t.hull];
	Vec3 best = world_->centerState(t.body).globalPosition;
	double bestD = INFINITY;
	for (size_t k = 0; k < def.modules.size(); ++k) {
		if (def.modules[k].type != type || t.sys.hp[k] <= 0) continue;
		Vec3 p = Add(o.globalPosition, b3RotateVector(o.rotation, def.modules[k].center));
		double dx = p.x - from.x, dy = p.y - from.y, dz = p.z - from.z, d2 = dx * dx + dy * dy + dz * dz;
		if (d2 < bestD) {
			bestD = d2;
			best = p;
		}
	}
	return best;
}

// Spread: uniform in a cone of half-angle `spread` around unit `aim`.
b3Vec3 Battle::Jitter(b3Vec3 aim, float spread) {
	b3Vec3 any = std::fabs(aim.x) < 0.9f ? b3Vec3{1, 0, 0} : b3Vec3{0, 1, 0};
	b3Vec3 u = b3Normalize(b3Cross(aim, any)), w = b3Cross(aim, u);
	float r = spread * (float)std::sqrt(random(0, 1)), th = (float)random(0, 2 * B3_PI);
	return b3Normalize(b3Add(aim, b3Add(b3MulSV(r * std::cos(th), u), b3MulSV(r * std::sin(th), w))));
}

// A locked laser fires: an instant beam at the target's centre, within the mount's spread. It hits
// the target if the ray meets its hull; nothing else on the way is checked (locks need a clear line).
void Battle::fireBeam(int i, int m, int target, const Vec3& muzzle, b3Vec3 d, const std::vector<BodyState>& origin) {
	const ModuleDef& g = hulls_[ships_[i].hull].modules[m];
	float range = b3Length(d);
	b3Vec3 dir = Jitter(b3MulSV(1.0f / std::max(range, 1e-3f), d), g.spread);
	Ship& t = ships_[target];
	const BodyState& to = origin[target];
	b3Vec3 o = b3InvRotateVector(to.rotation, Sub(muzzle, to.globalPosition));
	b3Vec3 ld = b3InvRotateVector(to.rotation, dir);
	float hitT = RayHull(hulls_[t.hull], o, ld);
	++totals_.beams;
	BattleEvent e{BattleEvent::Beam, Add(muzzle, b3MulSV(std::min(range, g.range), dir)), std::sqrt(g.damage) * 0.3f, -1};
	e.from = muzzle;
	if (hitT >= 0 && hitT <= g.range) {
		++totals_.beamHits;
		e.pos = Add(muzzle, b3MulSV(hitT, dir));
		e.ship = target;
		bool stopped = false;
		applyHit(target, o, ld, Shot{g.damage, g.penetration, g.kind}, stopped);
		if (stopped) events_.push_back(BattleEvent{BattleEvent::ShieldHit, e.pos, std::sqrt(g.damage) * 0.6f, target});
	}
	events_.push_back(e);
}

HitReport Battle::applyHit(int j, b3Vec3 o, b3Vec3 d, const Shot& shot, bool& stopped) {
	Ship& s = ships_[j];
	float absorbed = 0;
	Shot rest = AbsorbShield(s.sys, shot, &absorbed);
	if (absorbed > 0) {
		s.shieldHitAt = time();
		totals_.shieldAbsorbed += absorbed;
	}
	s.lastCombat = s.hitAt = time();
	stopped = rest.damage <= 0;
	if (stopped) ++totals_.shieldStops;
	HitReport h = ResolveHit(hulls_[s.hull], s.sys, o, d, rest);
	if (h.shipDestroyed || h.shipBrokenUp) killed_.push_back(j);
	return h;
}

// A plasma bolt bursts at `at`: every other ship within its splash radius of the burst (to the
// nearest point of its bounding sphere) takes a share falling off with distance, through its own shield.
void Battle::splash(const Vec3& at, const Projectile& p, int direct) {
	events_.push_back(BattleEvent{BattleEvent::Burst, at, p.splash, direct});
	if (p.splash <= 0) return;
	for (int k = 0; k < (int)ships_.size(); ++k) {
		Ship& s = ships_[k];
		if (k == direct || s.broken) continue;
		const HullDef& def = hulls_[s.hull];
		BodyState c = world_->centerState(s.body), o = world_->state(s.body);
		b3Vec3 toShip = Sub(c.globalPosition, at);
		float dist = std::max(0.0f, b3Length(toShip) - 0.5f * def.length);
		if (dist >= p.splash) continue;
		float share = 1.0f - dist / p.splash;
		b3Vec3 lo = b3InvRotateVector(o.rotation, Sub(at, o.globalPosition));
		b3Vec3 ld = b3Normalize(b3Sub(def.centerOfMass, lo));
		if (RayHull(def, lo, ld) < 0) continue;
		bool stopped = false;
		applyHit(k, lo, ld, Shot{p.damage * share, p.penetration * share, p.kind}, stopped);
		++totals_.splashHits;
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
			if (j == p.shooter) continue;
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
		if (p.kind == WeaponKind::PointDefence && !missiles_.empty()) {
			// Point defence rounds also meet missiles: the tick's path against each enemy missile.
			int hitMissile = -1;
			float bestT = hitT;
			for (int k = 0; k < (int)missiles_.size(); ++k) {
				const Missile& mi = missiles_[k];
				if (mi.dead || mi.side == p.side) continue;
				b3Vec3 vrel = b3Sub(p.vel, mi.vel);
				float vl = b3Length(vrel);
				if (vl <= 0) continue;
				b3Vec3 dir = b3MulSV(1.0f / vl, vrel);
				b3Vec3 rel = Sub(p.pos, mi.pos);
				float along = -b3Dot(rel, dir);
				float len = vl * kDt;
				if (along < 0 || along > len) continue;
				b3Vec3 closest = b3MulAdd(rel, along, dir);
				if (b3Dot(closest, closest) <= kMissileRadius * kMissileRadius && along < bestT) {
					bestT = along;
					hitMissile = k;
				}
			}
			if (hitMissile >= 0) {
				Missile& mi = missiles_[hitMissile];
				mi.hp -= p.damage;
				if (mi.hp <= 0) {
					mi.dead = true;
					++totals_.missilesShotDown;
					events_.push_back(BattleEvent{BattleEvent::Intercept, mi.pos, 8.0f, p.shooter});
				}
				continue;  // round spent
			}
		}
		if (hitShip >= 0) {
			bool stopped = false;
			HitReport h = applyHit(hitShip, hitO, hitD, Shot{p.damage, p.penetration, p.kind}, stopped);
			++totals_.hits;
			if (h.penetrated) ++totals_.penetrations;
			Vec3 at = Add(origin[hitShip].globalPosition, b3RotateVector(origin[hitShip].rotation, b3MulAdd(hitO, hitT, hitD)));
			events_.push_back(BattleEvent{stopped ? BattleEvent::ShieldHit : h.penetrated ? BattleEvent::Penetration : BattleEvent::Bounce, at,
										  std::sqrt(p.damage) * 0.6f, hitShip});
			if (p.kind == WeaponKind::Plasma) splash(at, p, hitShip);
			continue;  // round spent
		}
		p.pos = Add(p.pos, b3MulSV(kDt, p.vel));
		if (tick_ >= p.expires) continue;
		projectiles_[keep++] = p;
	}
	projectiles_.resize(keep);

	settleKills();
}

void Battle::sustain() {
	const double now = time();
	for (Ship& s : ships_) {
		if (s.wrecked) continue;
		ShipSystems& sys = s.sys;
		if (sys.shieldRegen > 0 && now - s.shieldHitAt >= kShieldDelay)
			sys.shield = std::min(sys.shieldMax, sys.shield + sys.shieldRegen * kDt);
		if (now - s.lastCombat < kOutOfCombat) continue;
		const HullDef& def = hulls_[s.hull];
		for (int f = 0; f < kFamilyCount; ++f)
			if (def.arsenal[f] > 0) sys.ammo[f] = std::min(def.arsenal[f], sys.ammo[f] + (float)(def.arsenal[f] / kRestock[f] * kDt));
	}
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
