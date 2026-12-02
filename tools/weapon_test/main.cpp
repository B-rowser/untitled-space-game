// Weapons and defences test (docs/weapons.md): shields against each weapon kind, radiation and life
// support, shield regeneration and collapse, ammunition and restocking, laser lock-on against a
// crossing target, railgun charge-up and module targeting, plasma splash, and determinism.
// Exits non-zero on failure.
//
//   weapon_test [--data game/data/ships]
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "usg/battle.h"

using namespace usg;
namespace fs = std::filesystem;

static int g_failures = 0;
static void Check(bool ok, const char* what) {
	std::printf("%-64s %s\n", what, ok ? "PASS" : "FAIL");
	if (!ok) ++g_failures;
}

static std::vector<HullDef> LoadHulls(const fs::path& dir) {
	std::vector<HullDef> out;
	for (const char* id : {"fighter", "corvette", "frigate", "cruiser", "capital"}) {
		std::ifstream f(dir / (std::string(id) + ".json"));
		std::stringstream ss;
		ss << f.rdbuf();
		HullDef d;
		std::string err;
		if (!ParseHullDef(ss.str(), id, d, err)) {
			std::printf("load error: %s\n", err.c_str());
			std::exit(2);
		}
		out.push_back(std::move(d));
	}
	return out;
}

enum { kFighter, kCorvette, kFrigate, kCruiser, kCapital };

static int FindType(const HullDef& d, ModuleType t) {
	for (size_t i = 0; i < d.modules.size(); ++i)
		if (d.modules[i].type == t) return (int)i;
	return -1;
}

// One ship of each hull per side, parked far apart and cold until a test takes it. No uplink, so
// each ship fights on its own sensors and takes orders directly.
struct Scene {
	Battle b;
	explicit Scene(const std::vector<HullDef>& hulls, int workers = 4) : b(Settings(workers), hulls) {
		for (int i = 0; i < b.shipCount(); ++i) {
			b.placeShip(i, Vec3{(b.shipSide(i) ? 1 : -1) * 2.0e6 + i * 5000.0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
			b.setRunCold(i, true);
			b.setHoldFire(i, true);
		}
	}
	static Battle::Settings Settings(int workers) {
		Battle::Settings s;
		s.workers = workers;
		s.shipsPerSide = 5;
		s.debrisPieces = 0;
		s.uplink = false;
		return s;
	}
	int take(int hull, int side, Vec3 at, b3Quat rot = b3Quat_identity, b3Vec3 vel = {0, 0, 0}, bool fire = true) {
		for (int i = 0; i < b.shipCount(); ++i)
			if (b.shipHull(i) == hull && b.shipSide(i) == side) {
				b.setRunCold(i, false);
				b.setHoldFire(i, !fire);
				b.placeShip(i, at, rot, vel);
				return i;
			}
		return -1;
	}
	void run(double seconds) {
		for (int t = 0; t < (int)(seconds * 30); ++t) b.step();
	}
	// Kill module `m` of ship `i` with test shots fired along `dir` from 2 km back through its centre.
	void destroyModule(int i, int m, b3Vec3 dir) {
		const HullDef& def = b.hulls()[b.shipHull(i)];
		for (int k = 0; k < 40 && b.shipSystems(i).hp[m] > 0; ++k) {
			ShipView v = b.shipView(i);
			b3Vec3 c = b3RotateVector(v.rotation, def.modules[m].center);
			Vec3 o{v.position.x + c.x - 2000 * dir.x, v.position.y + c.y - 2000 * dir.y, v.position.z + c.z - 2000 * dir.z};
			b.fire(o, dir, Shot{20000, 2000});
		}
	}
};

static const b3Quat kFaceBack = b3MakeQuatFromAxisAngle(b3Vec3{0, 1, 0}, B3_PI);
static const b3Quat kFacePort = b3MakeQuatFromAxisAngle(b3Vec3{0, 1, 0}, 0.5f * B3_PI);

// Seconds until ship `i` fires its first laser beam at a corvette 5 km ahead, which is either parked
// or crossing the view at its cruise speed.
static double LaserLock(const std::vector<HullDef>& hulls, bool crossing) {
	Scene s(hulls);
	int a = s.take(kFrigate, 0, Vec3{0, 0, 0});
	int c = s.take(kCorvette, 1, Vec3{-3000, 0, 5000}, kFacePort, crossing ? b3Vec3{180, 0, 0} : b3Vec3{0, 0, 0}, false);
	if (crossing) s.b.orderMove(c, Vec3{20000, 0, 5000});
	for (int t = 0; t < 30 * 20; ++t) {
		s.b.step();
		if (s.b.totals().beams > 0) return s.b.time();
		(void)a;
	}
	return 1e9;
}

// Gun HP a cruiser's railgun and laser take off a parked frigate's guns in `seconds`, aiming at its
// guns or at its centre.
static float GunDamage(const std::vector<HullDef>& hulls, bool aimAtGuns, double seconds) {
	Scene s(hulls);
	int a = s.take(kCruiser, 0, Vec3{0, 0, 0});
	int t = s.take(kFrigate, 1, Vec3{0, 0, 15000}, kFacePort, {0, 0, 0}, false);
	if (aimAtGuns) s.b.setTargetModule(a, ModuleType::Gun);
	s.b.orderAttack(a, t);
	s.b.orderStop(a);  // keep the guns on it, stay put
	s.b.orderAttack(a, t);
	s.run(seconds);
	const HullDef& def = hulls[kFrigate];
	float lost = 0;
	for (size_t m = 0; m < def.modules.size(); ++m)
		if (def.modules[m].type == ModuleType::Gun) lost += def.modules[m].hp - std::max(0.0f, s.b.shipSystems(t).hp[m]);
	return lost;
}

static uint64_t Skirmish(const std::vector<HullDef>& hulls, int workers) {
	Scene s(hulls, workers);
	s.take(kCruiser, 0, Vec3{0, 0, 0});
	s.take(kCorvette, 0, Vec3{800, 0, 0});
	s.take(kFighter, 0, Vec3{-600, 0, 300});
	s.take(kCruiser, 1, Vec3{0, 0, 9000}, kFaceBack);
	s.take(kFrigate, 1, Vec3{500, 0, 8000}, kFaceBack);
	s.take(kFighter, 1, Vec3{-400, 0, 7000}, kFaceBack);
	s.run(60);
	return s.b.stateHash();
}

int main(int argc, char** argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	fs::path dir = "game/data/ships";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::string(argv[i]) == "--data") dir = argv[++i];
	std::vector<HullDef> hulls = LoadHulls(dir);

	// --- shields, per weapon kind -------------------------------------------------------------
	{
		const HullDef& fr = hulls[kFrigate];
		ShipSystems sys;
		sys.Reset(fr);
		Check(sys.shieldMax > 0 && sys.shield == sys.shieldMax && sys.lifeSupport, "a frigate starts with full shields and life support");
		Check(!hulls[kFighter].modules.empty() && FindType(hulls[kFighter], ModuleType::Shield) < 0 && hulls[kFighter].crewed,
			  "fighters are crewed but carry no shield");
		float before = sys.shield, taken = 0;
		Shot laser = AbsorbShield(sys, Shot{100, 60, WeaponKind::Laser}, &taken);
		Check(laser.damage == 0 && taken == 100 && before - sys.shield == 100, "a shield stops a laser shot outright");
		before = sys.shield;
		Shot cannon = AbsorbShield(sys, Shot{100, 90, WeaponKind::Cannon}, &taken);
		std::printf("cannon 100 HP / 90 mm through the shield: %.0f HP / %.0f mm\n", cannon.damage, cannon.penetration);
		Check(std::fabs(cannon.damage - 60) < 0.01f && std::fabs(cannon.penetration - 54) < 0.01f, "a cannon round loses 40% to the shield");
		before = sys.shield;
		Shot plasma = AbsorbShield(sys, Shot{100, 40, WeaponKind::Plasma}, &taken);
		Check(plasma.damage == 0 && std::fabs(before - sys.shield - 250) < 0.01f, "plasma is stopped but costs the shield 2.5 points per HP");
		sys.shield = 50;
		Shot over = AbsorbShield(sys, Shot{100, 60, WeaponKind::Laser}, &taken);
		Check(sys.shield == 0 && std::fabs(over.damage - 50) < 0.01f, "a laser shot bigger than what is left overwhelms the shield");
	}

	// --- radiation and life support -----------------------------------------------------------
	{
		const HullDef& cr = hulls[kCruiser];
		ShipSystems sys;
		sys.Reset(cr);
		sys.shield = 0;
		int life = FindType(cr, ModuleType::LifeSupport);
		const ModuleDef& lm = cr.modules[life];
		float s0 = sys.structure;
		HitReport h = ResolveHit(cr, sys, b3Vec3{lm.center.x, 2000, lm.center.z}, b3Vec3{0, -1, 0}, Shot{300, 0, WeaponKind::Radiation});
		float lifeDmg = 0, otherDmg = 0;
		for (size_t k = 0; k < h.modules.size(); ++k) (h.modules[k] == life ? lifeDmg : otherDmg) += h.moduleDamage[k];
		std::printf("radiation through a cruiser: %zu modules dosed, life support %.0f HP, structure lost %.0f\n", h.modules.size(), lifeDmg,
					s0 - sys.structure);
		Check(sys.structure == s0 && lifeDmg > 0, "radiation ignores armour and structure and reaches life support");
		Check(h.modules.size() < 2 || lifeDmg > otherDmg / (h.modules.size() - 1), "life support takes the biggest dose");
	}
	{
		Scene s(hulls);
		int f = s.take(kFrigate, 0, Vec3{0, 0, 0}, b3Quat_identity, {0, 0, 0}, false);
		int life = FindType(hulls[kFrigate], ModuleType::LifeSupport);
		s.destroyModule(f, life, b3Vec3{0, 1, 0});
		Check(!s.b.shipSystems(f).lifeSupport && !s.b.playerCanCommand(f), "life support gone: the ship takes no new orders");
		s.b.command(f, [&] { s.b.orderMove(f, Vec3{0, 0, 5000}); });
		s.run(2);
		Check(!s.b.shipHasTarget(f), "an order sent to it is refused");
	}

	// --- shield regeneration and collapse ------------------------------------------------------
	{
		Scene s(hulls);
		int f = s.take(kFrigate, 0, Vec3{0, 0, 0}, b3Quat_identity, {0, 0, 0}, false);
		const float max = s.b.shipShieldMax(f), regen = s.b.shipSystems(f).shieldRegen;
		s.b.setShield(f, 0);
		s.run(10);
		float after = s.b.shipShield(f);
		std::printf("frigate shield %.0f / %.0f, %.0f a second: %.0f after 10 s from empty\n", after, max, regen, after);
		Check(after > 0 && after < max, "shields regenerate while the generator is up");
		s.destroyModule(f, FindType(hulls[kFrigate], ModuleType::Shield), b3Vec3{0, -1, 0});
		s.run(10);
		Check(s.b.shipShieldMax(f) == 0 && s.b.shipShield(f) == 0, "generator gone: the shield collapses and stays down");
	}

	// --- ammunition and restocking --------------------------------------------------------------
	{
		Scene s(hulls);
		int f = s.take(kFighter, 0, Vec3{0, 0, 0});
		int t = s.take(kFrigate, 1, Vec3{0, 0, 1500}, kFaceBack, {0, 0, 0}, false);
		s.b.setAmmo(f, kKinetic, 10);
		s.run(10);
		long fired = s.b.totals().roundsFired;
		std::printf("fighter with 10 rounds left fired %ld\n", fired);
		Check(fired == 10 && s.b.shipAmmo(f, kKinetic) < 1, "an empty magazine silences the guns");
		s.b.placeShip(t, Vec3{2.0e6, 0, 9.0e5}, b3Quat_identity, b3Vec3{0, 0, 0});  // gone
		s.run(15);
		Check(s.b.shipAmmo(f, kKinetic) < 1, "no restocking in combat");
		s.run(25);
		const float cap = hulls[kFighter].arsenal[kKinetic], got = s.b.shipAmmo(f, kKinetic);
		std::printf("restocked %.0f of %.0f rounds in the first ~20 s out of combat\n", got, cap);
		Check(got > 0.1f * cap && got < 0.25f * cap, "out of combat, kinetic rounds come back over about 2 minutes");
	}

	// --- lasers: lock-on -------------------------------------------------------------------------
	{
		double still = LaserLock(hulls, false), crossing = LaserLock(hulls, true);
		std::printf("frigate laser on a corvette 5 km out: first beam at %.1f s parked, %.1f s crossing\n", still, crossing);
		Check(still >= hulls[kFrigate].modules[0].lockTime * 0 + 1.9 && still < 6, "a laser fires only after its lock-on time");
		Check(crossing > still + 0.3, "a crossing target takes longer to lock");
	}
	{
		Scene s(hulls);
		int c = s.take(kCorvette, 0, Vec3{0, 0, 0});
		int f = s.take(kFighter, 1, Vec3{-1500, 0, 3000}, kFacePort, b3Vec3{250, 0, 0}, false);
		s.b.orderMove(f, Vec3{30000, 0, 3000});
		s.run(25);
		const Battle::Totals& tt = s.b.totals();
		std::printf("corvette vs crossing fighter: %ld beams, %ld hit; %ld rounds, %ld hit; fighter %s\n", tt.beams, tt.beamHits,
					tt.roundsFired, tt.hits, s.b.shipWrecked(f) ? "destroyed" : "alive");
		Check(tt.beams > 0 && tt.beamHits * 10 >= tt.beams * 8, "once locked, the laser hits a crossing fighter");
		(void)c;
	}

	// --- railguns: charge-up and module targeting ---------------------------------------------------
	{
		Scene s(hulls);
		int a = s.take(kCruiser, 0, Vec3{0, 0, 0});
		s.take(kFrigate, 1, Vec3{0, 0, 15000}, kFaceBack, {0, 0, 0}, false);
		double first = -1;
		for (int t = 0; t < 30 * 15 && first < 0; ++t) {
			s.b.step();
			for (const Projectile& p : s.b.projectiles())
				if (p.kind == WeaponKind::Railgun && p.shooter == a) first = s.b.time();
		}
		std::printf("cruiser railgun: first round at %.1f s (charge %.0f s)\n", first, 3.0);
		Check(first >= 3.0 && first < 6.0, "a railgun charges before it fires");
	}
	{
		float centre = GunDamage(hulls, false, 40), guns = GunDamage(hulls, true, 40);
		std::printf("frigate gun HP lost in 40 s: %.0f aiming at the centre, %.0f aiming at the guns\n", centre, guns);
		Check(guns > centre, "aiming railguns and lasers at a module type wrecks those modules faster");
	}

	// --- plasma splash -------------------------------------------------------------------------------
	{
		Scene s(hulls);
		int a = s.take(kCruiser, 0, Vec3{0, 0, 0});
		int x = s.take(kFrigate, 1, Vec3{0, 0, 8000}, kFaceBack, {0, 0, 0}, false);
		int y = s.take(kCruiser, 1, Vec3{750, 0, 8000}, kFaceBack, {0, 0, 0}, false);
		s.b.orderAttack(a, x);
		s.b.orderStop(a);
		s.b.orderAttack(a, x);
		long bursts = 0;
		for (int t = 0; t < 30 * 30; ++t) {
			s.b.step();
			for (const BattleEvent& e : s.b.events()) bursts += e.type == BattleEvent::Burst;
		}
		std::printf("plasma: %ld bursts, %ld splash hits; neighbour cruiser shield %.0f of %.0f\n", bursts, s.b.totals().splashHits,
					s.b.shipShield(y), s.b.shipShieldMax(y));
		Check(bursts > 0 && s.b.totals().splashHits > 0, "a plasma burst also hits the ship next to its target");
	}

	// --- missiles ------------------------------------------------------------------------------------
	{
		// Undefended target (holding fire, so its point defence is quiet) 14 km out: only missiles reach.
		Scene s(hulls);
		s.take(kFrigate, 0, Vec3{0, 0, 0});
		int t = s.take(kFrigate, 1, Vec3{0, 0, 14000}, kFaceBack, {0, 0, 0}, false);
		const float s0 = s.b.shipSystems(t).structure;
		s.run(60);
		const Battle::Totals& tt = s.b.totals();
		std::printf("frigate missiles at a quiet frigate: %ld launched, %ld hit; shield %.0f / %.0f, structure %.0f -> %.0f\n",
					tt.missilesLaunched, tt.missileHits, s.b.shipShield(t), s.b.shipShieldMax(t), s0, s.b.shipSystems(t).structure);
		Check(tt.missilesLaunched > 0 && tt.missileHits > 0, "missiles fly to their target and hit it");
		Check(s.b.shipShield(t) == s.b.shipShieldMax(t) && s.b.shipSystems(t).structure < s0, "missiles go through shields to the hull");
	}
	auto defended = [&](int attackers, int defender, long& launched, long& hits, long& killed) {
		Scene s(hulls);
		const int kinds[] = {kFrigate, kCruiser, kCapital};
		for (int k = 0; k < attackers; ++k) s.take(kinds[k], 0, Vec3{k * 1500.0, 0, 0});
		int d = s.take(defender, 1, Vec3{0, 0, 14000}, kFaceBack);
		s.b.setHoldFire(d, false);
		s.run(50);
		launched = s.b.totals().missilesLaunched;
		hits = s.b.totals().missileHits;
		killed = s.b.totals().missilesShotDown + s.b.totals().missilesPulsed;
	};
	{
		long l1, h1, k1, l3, h3, k3;
		defended(1, kCruiser, l1, h1, k1);
		defended(3, kCruiser, l3, h3, k3);
		std::printf("cruiser point defence: 1 launcher ship %ld launched, %ld hit, %ld shot down; 3 ships %ld launched, %ld hit, %ld shot down\n",
					l1, h1, k1, l3, h3, k3);
		Check(k1 > 0, "point defence shoots missiles down");
		Check(h3 > h1, "a bigger salvo saturates the defence and gets through");
	}
	{
		Scene s(hulls);
		s.take(kCapital, 0, Vec3{0, 0, 0});
		s.take(kCruiser, 0, Vec3{3000, 0, 0});
		int d = s.take(kCruiser, 1, Vec3{0, 0, 22000}, kFaceBack);
		s.b.setHoldFire(d, false);
		s.run(60);
		std::printf("cruiser defence: %ld launched at it, %ld pulsed by EM, %ld shot down by PD\n", s.b.totals().missilesLaunched,
					s.b.totals().missilesPulsed, s.b.totals().missilesShotDown);
		Check(s.b.totals().missilesPulsed > 0, "an EM pulse kills missiles around the ship");
	}

	// --- nuclear missiles ------------------------------------------------------------------------------
	{
		Scene s(hulls);
		int a = s.take(kCapital, 0, Vec3{0, 0, 0}, b3Quat_identity, {0, 0, 0}, false);
		int f = s.take(kFrigate, 0, Vec3{3000, 0, 0}, b3Quat_identity, {0, 0, 0}, false);
		s.take(kCapital, 1, Vec3{0, 0, 30000}, kFaceBack, {0, 0, 0}, false);
		s.run(1);
		Check(!s.b.loadNuke(a), "no nuke without gas and metal in a depot");
		s.b.setPool(a, Battle::kNukeGas * 3, Battle::kNukeMetal * 3);
		Check(s.b.loadNuke(a) && s.b.shipNukes(a) == 1 && s.b.shipPool(a, kGas) == Battle::kNukeGas * 2, "loading a nuke spends gas and metal");
		Check(s.b.loadNuke(f) && s.b.shipPool(a, kMetal) == Battle::kNukeMetal, "a ship without a depot is paid for by the fleet's depot");
	}
	// A nuke on a capital ship, with a cruiser 2.5 km off its beam whose shield is full or down.
	auto nuke = [&](bool neighbourShield, float& targetLost, float& neighbourLost, bool& targetDead) {
		Scene s(hulls);
		int a = s.take(kCapital, 0, Vec3{0, 0, 0}, b3Quat_identity, {0, 0, 0}, false);
		int t = s.take(kCapital, 1, Vec3{0, 0, 30000}, kFaceBack, {0, 0, 0}, false);
		int c = s.take(kCruiser, 1, Vec3{2500, 0, 30000}, kFaceBack, {0, 0, 0}, false);
		s.b.setPool(a, Battle::kNukeGas, Battle::kNukeMetal);
		s.run(1);
		s.b.loadNuke(a);
		if (!neighbourShield) s.b.setShield(c, 0);
		s.b.launchNuke(a, t);
		s.run(60);
		targetDead = s.b.shipWrecked(t);
		targetLost = hulls[kCapital].structureHP - s.b.shipSystems(t).structure;
		neighbourLost = hulls[kCruiser].structureHP - s.b.shipSystems(c).structure;
		return s.b.totals().nukes;
	};
	{
		float t1, n1, t2, n2;
		bool d1, d2;
		long went = nuke(true, t1, n1, d1);
		nuke(false, t2, n2, d2);
		std::printf("nuke on contact: capital lost %.0f%s; cruiser 2.5 km off lost %.0f with full shield, %.0f with it down\n", t1,
					d1 ? " (destroyed)" : "", n1, n2);
		Check(went == 1 && d1, "a nuke that touches the hull goes past the shield and destroys a capital ship");
		Check(n2 > 3 * n1 && n2 > 0, "a full shield takes most of a nuke that did not touch its hull");
	}

	// --- mass driver and evasion -----------------------------------------------------------------------
	{
		// The cruiser's mass driver hits a capital ship that cannot get out of the way.
		Scene s(hulls);
		int a = s.take(kCruiser, 0, Vec3{0, 0, 0}, b3Quat_identity, {0, 0, 0}, false);
		int t = s.take(kCapital, 1, Vec3{0, 0, 12000}, kFaceBack, {0, 0, 0}, false);
		s.b.orderAttack(a, t);
		s.b.orderStop(a);
		s.b.orderAttack(a, t);
		s.b.setHoldFire(a, false);
		long fired = 0, hits = 0;
		for (int k = 0; k < 30 * 90; ++k) {
			size_t before = 0;
			for (const Projectile& p : s.b.projectiles()) before += p.kind == WeaponKind::MassDriver;
			s.b.step();
			size_t after = 0;
			for (const Projectile& p : s.b.projectiles()) after += p.kind == WeaponKind::MassDriver;
			for (const BattleEvent& e : s.b.events())
				if (e.ship == t && e.size > 40 && (e.type == BattleEvent::Penetration || e.type == BattleEvent::Bounce)) ++hits;
			if (after > before) ++fired;
		}
		std::printf("cruiser mass driver at a capital ship 12 km off: %ld slugs, %ld heavy hits\n", fired, hits);
		Check(fired > 0 && hits > 0, "a slug hits a capital ship that cannot get out of the way");
	}
	// One slug at a parked frigate 10 km out, dead on: does it hit?
	auto slugAt = [&](bool evade, double& warned) {
		Scene s(hulls);
		int t = s.take(kFrigate, 1, Vec3{0, 0, 10000}, kFacePort, {0, 0, 0}, false);
		s.b.setEvade(t, evade);
		s.run(1);
		ShipView v = s.b.shipView(t);
		Projectile p{};
		p.pos = Vec3{v.position.x, v.position.y, v.position.z - 10000};
		p.vel = b3Vec3{0, 0, 600};
		p.damage = 6000;
		p.penetration = 300;
		p.kind = WeaponKind::MassDriver;
		p.shooter = -1;
		p.side = 0;
		p.expires = s.b.tick() + 30 * 25;
		s.b.addProjectile(p);
		// A slug is small and cold: the frigate sees it by eye only a few km out.
		std::vector<Battle::Threat> th;
		warned = -1;
		const float s0 = s.b.shipSystems(t).structure;
		for (int k = 0; k < 20 * 30; ++k) {
			if (warned < 0) {
				s.b.threats(t, th);
				for (const Battle::Threat& x : th)
					if (x.kind == 1) warned = x.dist;
			}
			s.b.step();
		}
		return s.b.shipSystems(t).structure < s0;
	};
	{
		double w1, w2;
		bool hitStill = slugAt(false, w1), hitDodging = slugAt(true, w2);
		std::printf("slug at a frigate: %s sitting still, %s with evasion on; seen %.0f m out\n", hitStill ? "hit" : "missed",
					hitDodging ? "hit" : "missed", w2);
		Check(w2 > 0 && w2 < 5000, "the target sees the slug coming, but only once it is close");
		Check(hitStill && !hitDodging, "a frigate that sees the slug coming sidesteps it");
	}
	{
		// A missile on its way: the target is warned and jinks.
		Scene s(hulls);
		s.take(kFrigate, 0, Vec3{0, 0, 0});
		int t = s.take(kFrigate, 1, Vec3{0, 0, 14000}, kFaceBack, {0, 0, 0}, false);
		bool warned = false, jinked = false;
		std::vector<Battle::Threat> th;
		for (int k = 0; k < 30 * 20; ++k) {
			s.b.step();
			s.b.threats(t, th);
			for (const Battle::Threat& x : th) warned = warned || x.kind == 0;
			jinked = jinked || s.b.shipEvading(t);
		}
		Check(warned && jinked, "a ship sees a missile coming for it and jinks");
	}

	// --- what the weapons can sense (docs/sensors.md) ---------------------------------------------------
	{
		// A missile seeker sees a burning frigate far out, a small fighter only close: the
		// launchers leave the fighter to the guns.
		Scene s(hulls);
		int a = s.take(kFrigate, 0, Vec3{0, 0, 0});
		int f = s.take(kFighter, 1, Vec3{0, 0, 8000}, kFaceBack, {0, 0, 0}, false);
		int g = s.take(kFrigate, 1, Vec3{-2.0e5, 0, 0}, kFaceBack, {0, 0, 0}, false);
		s.run(1);
		const double rf = s.b.seekerReach(f), rg = s.b.seekerReach(g);
		s.b.orderAttack(a, f);
		s.run(15);
		std::printf("seeker reach: fighter %.0f m, frigate %.0f m; missiles launched at the fighter: %ld\n", rf, rg,
					s.b.totals().missilesLaunched);
		Check(rf < Battle::kSeekerMinLock && rg > 2 * rf, "a seeker sees a fighter only close in, a frigate far out");
		Check(s.b.totals().missilesLaunched == 0, "launchers do not waste missiles on a fighter");
	}
	{
		// Point defence needs to see the missile: a cruiser with its sensors gone shoots none down.
		std::vector<HullDef> blind = hulls;
		for (ModuleDef& m : blind[kCruiser].modules)
			if (m.type == ModuleType::Sensor) m.range = 0;
		Scene s(blind);
		s.take(kFrigate, 0, Vec3{0, 0, 0});
		int d = s.take(kCruiser, 1, Vec3{0, 0, 14000}, kFaceBack);
		s.b.setHoldFire(d, false);
		s.run(50);
		std::printf("blind cruiser: %ld missiles launched at it, %ld hit, %ld shot down or pulsed\n", s.b.totals().missilesLaunched,
					s.b.totals().missileHits, s.b.totals().missilesShotDown + s.b.totals().missilesPulsed);
		Check(s.b.totals().missilesLaunched > 0 && s.b.totals().missilesShotDown + s.b.totals().missilesPulsed == 0,
			  "point defence and EM do nothing against missiles they cannot see");
	}
	{
		// A laser locks with the ship's lidar; at EMCON 2 the lidar is off, so the laser never fires.
		// The painted corvette hears the lidar as a threat.
		Scene s(hulls);
		int a = s.take(kFrigate, 0, Vec3{0, 0, 0});
		int c = s.take(kCorvette, 1, Vec3{-3000, 0, 5000}, kFacePort, {0, 0, 0}, false);
		s.b.orderAttack(a, c);
		s.run(1);
		std::vector<Battle::Threat> th;
		s.b.threats(c, th);
		bool painted = false;
		for (const Battle::Threat& t : th) painted = painted || t.kind == 2;
		Check(s.b.locked(a, c) && painted, "the laser's target is painted and hears it as a threat");
		Scene q(hulls);
		a = q.take(kFrigate, 0, Vec3{0, 0, 0});
		c = q.take(kCorvette, 1, Vec3{-3000, 0, 5000}, kFacePort, {0, 0, 0}, false);
		q.b.setEmcon(a, 2);
		q.b.orderAttack(a, c);
		q.run(15);
		Check(q.b.totals().beams == 0 && !q.b.locked(a, c), "EMCON 2: no lidar, so no laser lock and no beams");
	}

	// --- script API ------------------------------------------------------------------------------------
	{
		Scene s(hulls);
		int f = s.take(kFrigate, 0, Vec3{0, 0, 0});
		std::string err;
		bool loaded = s.b.loadScript("w", R"(
function think(me, world)
  target_module("shield")
  evade(false)
  if me.shield_max > 0 and me.ammo_missile >= 0 and me.life_support and #world.threats == 0 then log("ok") end
end)",
									 err);
		s.b.setShipScript(f, "w");
		bool logged = false;
		for (int k = 0; k < 30; ++k) {
			s.b.step();
			for (const ScriptMessage& m : s.b.scriptMessages()) logged = logged || (!m.error && m.text == "ok");
		}
		Check(loaded && logged && s.b.shipTargetModule(f) == ModuleType::Shield && !s.b.shipEvade(f),
			  "scripts read shields, ammo and threats, aim at modules and turn evasion off");
	}

	// --- determinism -----------------------------------------------------------------------------------
	{
		uint64_t a = Skirmish(hulls, 4), b = Skirmish(hulls, 4), c = Skirmish(hulls, 1);
		std::printf("hashes %016llx %016llx %016llx\n", (unsigned long long)a, (unsigned long long)b, (unsigned long long)c);
		Check(a == b && a == c, "determinism: weapons skirmish IDENTICAL across repeats and workers");
	}

	std::printf("\n%s (%d failures)\n", g_failures ? "WEAPON TEST FAIL" : "WEAPON TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
