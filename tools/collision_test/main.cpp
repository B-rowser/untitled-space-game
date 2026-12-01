// Collision test: ships avoid each other, rams land, impacts damage both ships by size, and it
// all stays deterministic. Exits non-zero on failure.
//
//   collision_test [--data game/data/ships]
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
	std::printf("%-62s %s\n", what, ok ? "PASS" : "FAIL");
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

// One ship of each hull per side, guns off. Every ship is parked far away and cold until a test
// picks it with `take`.
struct Scene {
	Battle b;
	explicit Scene(const std::vector<HullDef>& hulls, bool avoidance = true, bool guns = false) : b(Settings(avoidance, guns), hulls) {
		for (int i = 0; i < b.shipCount(); ++i) {
			b.placeShip(i, Vec3{(b.shipSide(i) ? 1 : -1) * 2.0e6 + i * 5000.0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
			b.setRunCold(i, true);
		}
	}
	static Battle::Settings Settings(bool avoidance, bool guns) {
		Battle::Settings s;
		s.shipsPerSide = 5;
		s.debrisPieces = 0;
		s.autoFire = guns;
		s.avoidance = avoidance;
		return s;
	}
	int take(int hull, int side, Vec3 at, b3Quat rot = b3Quat_identity, b3Vec3 vel = {0, 0, 0}) {
		for (int i = 0; i < b.shipCount(); ++i)
			if (b.shipHull(i) == hull && b.shipSide(i) == side) {
				b.setRunCold(i, false);
				b.placeShip(i, at, rot, vel);
				return i;
			}
		return -1;
	}
	double gap(int i, int j) {
		ShipView a = b.shipView(i), c = b.shipView(j);
		double dx = a.position.x - c.position.x, dy = a.position.y - c.position.y, dz = a.position.z - c.position.z;
		return std::sqrt(dx * dx + dy * dy + dz * dz);
	}
	float health(int i) { return b.shipSystems(i).structure; }
};

static const b3Quat kFaceBack = b3MakeQuatFromAxisAngle(b3Vec3{0, 1, 0}, B3_PI);

// Two frigates flying straight at each other's start point.
static double HeadOn(const std::vector<HullDef>& hulls, bool avoidance, long& impacts) {
	Scene s(hulls, avoidance);
	int a = s.take(kFrigate, 0, Vec3{0, 0, 0});
	int c = s.take(kFrigate, 1, Vec3{0, 0, 8000}, kFaceBack);
	s.b.orderMove(a, Vec3{0, 0, 8000});
	s.b.orderMove(c, Vec3{0, 0, 0});
	double closest = 1e9;
	for (int t = 0; t < 30 * 90 && !s.b.shipWrecked(a) && !s.b.shipWrecked(c); ++t) {
		s.b.step();
		closest = std::min(closest, s.gap(a, c));
	}
	impacts = s.b.totals().impacts;
	return closest;
}

int main(int argc, char** argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	fs::path dir = "game/data/ships";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::string(argv[i]) == "--data") dir = argv[++i];
	std::vector<HullDef> hulls = LoadHulls(dir);

	{
		long hitsOff = 0, hitsOn = 0;
		double off = HeadOn(hulls, false, hitsOff);
		double on = HeadOn(hulls, true, hitsOn);
		std::printf("head-on frigates: closest %.0f m with avoidance (%ld impacts), %.0f m without (%ld impacts)\n", on, hitsOn, off,
					hitsOff);
		Check(hitsOff > 0, "without avoidance, head-on frigates collide");
		Check(hitsOn == 0 && on > hulls[kFrigate].length, "with avoidance, they pass each other");
	}
	{
		// A fighter crossing a capital ship's path gives way; the capital barely changes course.
		Scene s(hulls);
		int cap = s.take(kCapital, 0, Vec3{0, 0, 0});
		const double L = hulls[kCapital].length;  // fighter crosses just ahead of the capital's bow
		int f = s.take(kFighter, 1, Vec3{-L, 0, 0.8 * L}, b3MakeQuatFromAxisAngle(b3Vec3{0, 1, 0}, B3_PI / 2));
		s.b.orderMove(cap, Vec3{0, 0, 2.7 * L});
		s.b.orderMove(f, Vec3{L, 0, 0.8 * L});
		for (int t = 0; t < 30 * 60; ++t) s.b.step();
		ShipView v = s.b.shipView(cap);
		std::printf("fighter crossing a capital: %ld impacts, capital off its line by %.1f m\n", s.b.totals().impacts,
					std::sqrt(v.position.x * v.position.x + v.position.y * v.position.y));
		Check(s.b.totals().impacts == 0, "fighter gives way to a capital ship");
	}
	{
		// Corvette rams a frigate that is moving across its bow.
		Scene s(hulls);
		int r = s.take(kCorvette, 0, Vec3{0, 0, 0});
		int t = s.take(kFrigate, 1, Vec3{-800, 0, 2500}, b3MakeQuatFromAxisAngle(b3Vec3{0, 1, 0}, B3_PI / 2), b3Vec3{40, 0, 0});
		s.b.orderMove(t, Vec3{6000, 0, 2500});
		s.b.step();
		s.b.orderRam(r, t);
		float h0r = s.health(r), h0t = s.health(t);
		for (int k = 0; k < 30 * 90 && s.b.totals().rams == 0; ++k) s.b.step();
		std::printf("corvette rams frigate: rams %ld, corvette %.0f -> %.0f, frigate %.0f -> %.0f, ram order %d\n", s.b.totals().rams,
					h0r, s.health(r), h0t, s.health(t), s.b.shipRamTarget(r));
		Check(s.b.totals().rams == 1, "ram order reaches a moving target");
		Check(s.health(r) < h0r && s.health(t) < h0t, "a ram damages both ships");
		Check(s.b.shipRamTarget(r) == -1, "ram order clears on impact");
	}
	{
		// Fighter rams a capital ship: the fighter is destroyed, the capital hardly notices.
		Scene s(hulls);
		int cap = s.take(kCapital, 1, Vec3{0, 0, 2500});
		int f = s.take(kFighter, 0, Vec3{0, 0, 0});
		s.b.step();
		s.b.orderRam(f, cap);
		float h0 = s.health(cap);
		for (int k = 0; k < 30 * 60 && s.b.totals().rams == 0; ++k) s.b.step();
		for (int k = 0; k < 5; ++k) s.b.step();
		float lost = (h0 - s.health(cap)) / h0;
		std::printf("fighter rams capital: rams %ld, fighter wrecked %d, capital lost %.2f%% structure\n", s.b.totals().rams,
					(int)s.b.shipWrecked(f), lost * 100);
		Check(s.b.totals().rams == 1 && s.b.shipWrecked(f), "fighter ramming a capital ship is destroyed");
		Check(lost < 0.02f, "capital ship loses under 2% structure to a fighter");
	}
	{
		// Frigate rams a frigate head-on at full speed: both break up.
		Scene s(hulls, false);
		int a = s.take(kFrigate, 0, Vec3{0, 0, 0});
		int c = s.take(kFrigate, 1, Vec3{0, 0, 4000}, kFaceBack);
		s.b.step();
		s.b.orderRam(a, c);
		s.b.orderMove(c, Vec3{0, 0, -4000});
		for (int k = 0; k < 30 * 90 && !(s.b.shipWrecked(a) && s.b.shipWrecked(c)); ++k) s.b.step();
		std::printf("frigates ram head-on: wrecked %d %d, structure %.0f %.0f, impacts %ld, rams %ld\n", (int)s.b.shipWrecked(a),
					(int)s.b.shipWrecked(c), s.health(a), s.health(c), s.b.totals().impacts, s.b.totals().rams);
		Check(s.b.shipWrecked(a) && s.b.shipWrecked(c), "head-on frigate ram destroys both");
		Check(s.b.totals().rams == 1, "ram counted once");
	}
	{
		// Attack order: a frigate closes on a far enemy frigate and its guns pick that one.
		Scene s(hulls, true, true);
		int a = s.take(kFrigate, 0, Vec3{0, 0, 0});
		int t = s.take(kFrigate, 1, Vec3{0, 0, 25000}, kFaceBack);
		int decoy = s.take(kCorvette, 1, Vec3{3000, 0, 4000}, kFaceBack);
		s.b.setFireAtWill(t, false);
		s.b.setFireAtWill(decoy, false);
		// Hold fire first: with the decoy well inside gun range, nothing is fired.
		s.b.setHoldFire(a, true);
		for (int k = 0; k < 30 * 10; ++k) s.b.step();
		Check(s.b.totals().roundsFired == 0, "hold fire keeps the guns quiet with an enemy in range");
		s.b.orderAttack(a, t);
		Check(!s.b.shipHoldFire(a), "an attack order lifts hold fire");
		float h0 = s.health(t), d0 = s.health(decoy);
		for (int k = 0; k < 30 * 200 && !s.b.shipWrecked(t); ++k) s.b.step();
		const double hitsOnTarget = h0 - s.health(t);
		double gap = s.gap(a, t);
		std::printf("attack order: gap %.0f m, target structure %.0f -> %.0f (wrecked %d), decoy %.0f -> %.0f, order %d\n", gap, h0,
					s.health(t), (int)s.b.shipWrecked(t), d0, s.health(decoy), s.b.shipAttackTarget(a));
		Check(s.b.shipAttackTarget(a) == t || s.b.shipWrecked(t), "attack order holds until the target is gone");
		Check(hitsOnTarget > 0 || s.b.shipWrecked(t), "the attacker closes in and its guns hit the ordered target");
	}
	{
		// Determinism: a crowded battle with avoidance and a ram, repeated and with more workers.
		auto run = [&](int workers) {
			Battle::Settings st;
			st.shipsPerSide = 30;
			st.debrisPieces = 2000;
			st.workers = workers;
			Battle b(st, hulls);
			for (int i = 0; i < b.shipCount(); ++i) b.orderMove(i, Vec3{0, 0, 0});
			for (int t = 0; t < 30 * 40; ++t) {
				if (t == 30) b.orderRam(0, b.shipCount() - 1);
				b.step();
			}
			std::printf("crowd: impacts %ld, rams %ld, destroyed %ld\n", b.totals().impacts, b.totals().rams, b.totals().shipsDestroyed);
			return b.stateHash();
		};
		uint64_t h1 = run(1), h2 = run(1), h4 = run(4);
		std::printf("hashes %016llx %016llx %016llx\n", (unsigned long long)h1, (unsigned long long)h2, (unsigned long long)h4);
		Check(h1 == h2 && h1 == h4, "determinism: collisions IDENTICAL across repeats and workers");
	}

	std::printf("\n%s (%d failures)\n", g_failures ? "COLLISION TEST FAIL" : "COLLISION TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
