// Battle missiles (docs/weapons.md): guided missiles, their warheads, and nuclear loading.
//
// A missile is a point with a fuel tank: while it has fuel it accelerates at up to `accel`, steering
// by zero-effort-miss guidance on its target: its own seeker when the target is within
// seekerReach (small, cold targets are hard to see), else the launching side's track over the
// datalink, else it flies straight on. Out of fuel it coasts. It hits on contact with its target's hull, or bursts when it
// passes closest to it. Shields do not stop missiles. Point defence rounds and EM pulses can kill
// them first (battle_combat.cpp); a salvo bigger than the defence can handle gets through.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

namespace {

constexpr float kNavGain = 3.0f;              // guidance constant
constexpr float kMissileStructure = 0.5f;     // of a conventional warhead's damage, to the structure
constexpr float kMissileModules = 1.0f;       // of it, to modules within the blast (with falloff)
constexpr float kNukeModuleShare = 0.15f;     // of what gets past the shield, to every module

b3Vec3 Sub(const Vec3& a, const Vec3& b) { return b3Vec3{(float)(a.x - b.x), (float)(a.y - b.y), (float)(a.z - b.z)}; }
Vec3 Add(const Vec3& a, b3Vec3 d) { return Vec3{a.x + d.x, a.y + d.y, a.z + d.z}; }

}  // namespace

int Battle::nearestMissile(int ship, const Vec3& from, double range) const {
	int best = -1;
	double bestD = range * range;
	const int side = ships_[ship].side;
	for (int k = 0; k < (int)missiles_.size(); ++k) {
		const Missile& m = missiles_[k];
		if (m.dead || m.side == side || !missileSeen(ship, m)) continue;
		b3Vec3 d = Sub(m.pos, from);
		double d2 = (double)b3Dot(d, d);
		if (d2 < bestD) {
			bestD = d2;
			best = k;
		}
	}
	return best;
}

void Battle::launch(int i, int m, int target, bool nuclear, const BodyState& origin, const BodyState& center) {
	const ModuleDef& g = hulls_[ships_[i].hull].modules[m];
	Missile mi{};
	mi.pos = Add(origin.globalPosition, b3RotateVector(origin.rotation, g.center));
	b3Vec3 to = Sub(world_->centerState(ships_[target].body).globalPosition, mi.pos);
	float l = b3Length(to);
	b3Vec3 dir = l > 1e-3f ? b3MulSV(1.0f / l, to) : b3RotateVector(origin.rotation, b3Vec3{0, 0, 1});
	mi.vel = b3MulAdd(center.linearVelocity, g.muzzleVelocity, dir);
	mi.shooter = i;
	mi.side = ships_[i].side;
	mi.target = target;
	mi.accel = g.missileAccel;
	mi.fuel = g.burn;
	mi.hp = g.missileHp;
	mi.nuclear = nuclear;
	mi.damage = nuclear ? kNukeDamage : g.damage;
	mi.blast = nuclear ? kNukeBlast : g.splash;
	mi.launched = time();
	missiles_.push_back(mi);
	++totals_.missilesLaunched;
	ships_[i].lastCombat = time();
	events_.push_back(BattleEvent{BattleEvent::Launch, mi.pos, nuclear ? 40.0f : 10.0f, i});
}

bool Battle::loadNuke(int ship) {
	if (ship < 0 || ship >= (int)ships_.size() || ships_[ship].wrecked) return false;
	const HullDef& def = hulls_[ships_[ship].hull];
	int launchers = 0;
	for (size_t m = 0; m < def.modules.size(); ++m)
		if (def.modules[m].type == ModuleType::Gun && def.modules[m].kind == WeaponKind::Missile && ships_[ship].sys.hp[m] > 0) ++launchers;
	if (launchers == 0 || ships_[ship].nukes >= kMaxNukes * launchers) return false;
	// Paid from the ship's own depot, else from its mothership's (which it must be linked to).
	bool paid = ships_[ship].sys.depotCapacity > 0 && spend(ship, kNukeGas, kNukeMetal);
	int mother = mothership_[ships_[ship].side];
	if (mother < 0)  // no uplink chain (tests): the side's biggest depot ship
		for (int k = 0; k < (int)ships_.size(); ++k)
			if (ships_[k].side == ships_[ship].side && !ships_[k].wrecked && ships_[k].sys.depotCapacity > 0 &&
				(mother < 0 || hulls_[ships_[k].hull].mass > hulls_[ships_[mother].hull].mass))
				mother = k;
	if (!paid && mother >= 0 && mother != ship && shipLinked(ship)) paid = spend(mother, kNukeGas, kNukeMetal);
	if (!paid) return false;
	++ships_[ship].nukes;
	return true;
}

bool Battle::launchNuke(int ship, int target) {
	if (ship < 0 || ship >= (int)ships_.size() || target < 0 || target >= (int)ships_.size()) return false;
	Ship& s = ships_[ship];
	if (s.wrecked || s.nukes <= 0 || ships_[target].wrecked || s.cruise != Cruise::Off) return false;
	const std::vector<Track>& seen = knowledge(ship);
	if (target >= (int)seen.size() || !seen[target].known) return false;
	const HullDef& def = hulls_[s.hull];
	for (size_t m = 0; m < def.modules.size(); ++m) {
		const ModuleDef& g = def.modules[m];
		if (g.type != ModuleType::Gun || g.kind != WeaponKind::Missile) continue;
		if (HealthFactor(s.sys.hp[m], g.hp) * s.sys.powerFraction[m] <= 0) continue;
		launch(ship, (int)m, target, true, world_->state(s.body), world_->centerState(s.body));
		--s.nukes;
		return true;
	}
	return false;
}

bool Battle::damageShip(int j, const HitReport& h) {
	ships_[j].lastCombat = ships_[j].hitAt = time();
	if (h.shipDestroyed || h.shipBrokenUp) killed_.push_back(j);
	return h.shipDestroyed;
}

// A warhead goes off at `at`. `contact` is the ship whose hull it touched, or -1.
void Battle::detonate(Missile& mi, const Vec3& at, int contact) {
	mi.dead = true;
	events_.push_back(BattleEvent{mi.nuclear ? BattleEvent::Nuke : BattleEvent::Blast, at, mi.blast, contact});
	if (mi.nuclear) ++totals_.nukes;
	for (int k = 0; k < (int)ships_.size(); ++k) {
		Ship& s = ships_[k];
		if (s.broken || s.cruise == Cruise::Cruising) continue;  // derelicts take blasts too
		const HullDef& def = hulls_[s.hull];
		BodyState c = world_->centerState(s.body), o = world_->state(s.body);
		float dist = k == contact ? 0.0f : std::max(0.0f, b3Length(Sub(c.globalPosition, at)) - 0.5f * def.length);
		if (dist >= mi.blast) continue;
		float f = 1.0f - dist / mi.blast;
		b3Vec3 local = b3InvRotateVector(o.rotation, Sub(at, o.globalPosition));
		if (k == contact) ++totals_.missileHits;
		if (!mi.nuclear) {
			// Hull and the modules near the burst; shields and armour do not help.
			HitReport h = BlastHit(def, s.sys, local, mi.damage * f * kMissileStructure, mi.damage * f * kMissileModules, mi.blast);
			damageShip(k, h);
			continue;
		}
		// Nuclear: the shield takes a share of the total as big as its charge (a full shield takes it
		// all), unless the warhead went off against the hull itself; what is left hits the structure
		// and every module.
		float total = mi.damage * f, absorbed = 0;
		if (k != contact && s.sys.shieldMax > 0 && s.sys.shield > 0) {
			// Tim: shields that take 70% of it leave 30% for the hull. The burst also flattens them.
			absorbed = total * (s.sys.shield / s.sys.shieldMax);
			s.sys.shield = std::max(0.0f, s.sys.shield - absorbed);
			s.shieldHitAt = time();
			totals_.shieldAbsorbed += absorbed;
		}
		float rest = total - absorbed;
		HitReport h = BlastHit(def, s.sys, local, rest, rest * kNukeModuleShare, 0.0f);
		damageShip(k, h);
	}
}

void Battle::advanceMissiles() {
	if (missiles_.empty()) return;
	const double now = time();
	for (Missile& mi : missiles_) {
		if (mi.dead) continue;
		if (now - mi.launched > kMissileLife) {
			mi.dead = true;
			++totals_.missilesLost;
			continue;
		}
		const bool live = mi.target >= 0 && !ships_[mi.target].wrecked && !ships_[mi.target].sys.destroyed &&
						  ships_[mi.target].cruise != Cruise::Cruising;
		BodyState tc{}, to{};
		b3Vec3 a{0, 0, 0};
		if (live) {
			tc = world_->centerState(ships_[mi.target].body);
			to = world_->state(ships_[mi.target].body);
			// Where it thinks the target is: its own seeker close in, else the side's track over the
			// datalink. With neither it has nothing to steer on.
			Vec3 tp = tc.globalPosition;
			b3Vec3 tv = tc.linearVelocity;
			const double d = b3Length(Sub(tp, mi.pos));
			mi.seeker = d <= seekerReach(mi.target) && !occluded(mi.pos, tp);
			bool guided = mi.seeker;
			if (!guided) {
				const Track& tr = tracks_[mi.side][mi.target];
				if (tr.known) {
					double age = now - tr.seen;
					tp = Vec3{tr.pos.x + tr.vel.x * age, tr.pos.y + tr.vel.y * age, tr.pos.z + tr.vel.z * age};
					tv = tr.vel;
					guided = true;
				}
			}
			if (!guided) tp = Add(mi.pos, b3MulSV(1000.0f, mi.vel)), tv = mi.vel;  // dead ahead: no steering
			b3Vec3 r = Sub(tp, mi.pos), v = b3Sub(tv, mi.vel);
			float range = b3Length(r);
			float closing = -b3Dot(r, v) / std::max(range, 1e-3f);
			float tgo = range / std::max(closing, 50.0f);
			// Zero-effort miss: where the target ends up relative to us if nobody steers.
			b3Vec3 zem = b3MulAdd(r, tgo, v);
			a = b3MulSV(kNavGain / std::max(tgo * tgo, 0.01f), zem);
			float al = b3Length(a);
			if (mi.fuel > 0) {
				if (al > mi.accel) a = b3MulSV(mi.accel / al, a);
				// Whatever thrust steering leaves goes into closing faster.
				float spare = std::sqrt(std::max(0.0f, mi.accel * mi.accel - b3Dot(a, a)));
				if (range > 1e-3f) a = b3MulAdd(a, spare, b3MulSV(1.0f / range, r));
			} else {
				a = {0, 0, 0};
			}
		}
		if (mi.fuel > 0) mi.fuel = std::max(0.0f, mi.fuel - kDt);
		mi.vel = b3MulAdd(mi.vel, kDt, a);
		Vec3 start = mi.pos;
		mi.pos = Add(mi.pos, b3MulSV(kDt, mi.vel));
		if (!live) continue;

		// Contact: the tick's path, relative to the target's motion, against its hull.
		const HullDef& def = hulls_[ships_[mi.target].hull];
		b3Vec3 vrel = b3Sub(mi.vel, tc.linearVelocity);
		float len = b3Length(vrel) * kDt;
		Vec3 shipStart = Add(to.globalPosition, b3MulSV(-kDt, tc.linearVelocity));
		if (len > 0) {
			b3Vec3 o = b3InvRotateVector(to.rotation, Sub(start, shipStart));
			b3Vec3 d = b3InvRotateVector(to.rotation, b3MulSV(1.0f / (len / kDt), vrel));
			float t = RayHull(def, o, d);
			if (t >= 0 && t <= len) {
				detonate(mi, Add(to.globalPosition, b3RotateVector(to.rotation, b3MulAdd(o, t, d))), mi.target);
				continue;
			}
		}
		// Proximity: burst at the closest pass if that is within the blast of the hull.
		b3Vec3 r = Sub(tc.globalPosition, mi.pos);
		float dist = b3Length(r) - 0.5f * def.length;
		if (b3Dot(r, vrel) < 0 && dist < 0.5f * mi.blast) detonate(mi, mi.pos, -1);
	}
	size_t keep = 0;
	for (size_t k = 0; k < missiles_.size(); ++k)
		if (!missiles_[k].dead) missiles_[keep++] = missiles_[k];
	missiles_.resize(keep);
	settleKills();
}

}  // namespace usg
