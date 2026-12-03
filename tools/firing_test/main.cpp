// Firing solutions test (docs/flight.md, docs/ship-designs.md): guns bear only inside their arcs,
// hulls yaw and pitch to bring guns onto a target, and ships circle what they fight.
// Exits non-zero on failure.
//
//   firing_test [--data game/data/ships]
#include <algorithm>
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
	std::printf("%-74s %s\n", what, ok ? "PASS" : "FAIL");
	if (!ok) ++g_failures;
}

enum { kFighter, kCorvette, kFrigate, kCruiser, kCapital };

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

struct Scene {
	Battle b;
	const std::vector<HullDef>& hulls;
	int ship[2][5];
	Scene(const std::vector<HullDef>& h, bool fire, const MapDef* map = nullptr) : b(Settings(fire), h, map), hulls(h) {
		for (int i = 0; i < b.shipCount(); ++i) {
			ship[b.shipSide(i)][b.shipHull(i)] = i;
			b.placeShip(i, Vec3{(b.shipSide(i) ? 1 : -1) * 8.0e5, 0, i * 20000.0}, b3Quat_identity, b3Vec3{0, 0, 0});
		}
	}
	static Battle::Settings Settings(bool fire) {
		Battle::Settings s;
		s.shipsPerSide = 5;
		s.debrisPieces = 0;
		s.autoFire = fire;
		s.uplink = false;
		return s;
	}
	b3Vec3 to(int i, int j) {  // unit vector from i to j in i's hull space
		ShipView a = b.shipView(i), c = b.shipView(j);
		b3Vec3 d{(float)(c.position.x - a.position.x), (float)(c.position.y - a.position.y), (float)(c.position.z - a.position.z)};
		return b3Normalize(b3InvRotateVector(a.rotation, d));
	}
	double dist(int i, int j) {
		ShipView a = b.shipView(i), c = b.shipView(j);
		return std::sqrt(std::pow(a.position.x - c.position.x, 2) + std::pow(a.position.y - c.position.y, 2) + std::pow(a.position.z - c.position.z, 2));
	}
	// Share of the aimed firepower whose arc holds the target now.
	float bearing(int i, int j) {
		const HullDef& d = hulls[b.shipHull(i)];
		b3Vec3 u = to(i, j);
		double r = dist(i, j);
		float in = 0, all = 0;
		for (const ModuleDef& m : d.modules) {
			if (!AimedGun(m) || r > m.range) continue;
			all += m.damage * m.rate;
			if (b3Dot(u, m.facing) >= std::cos(m.arc)) in += m.damage * m.rate;
		}
		return all > 0 ? in / all : 0;
	}
	// The most any attitude could bring to bear on j from here.
	float possible(int i, int j) {
		const HullDef& d = hulls[b.shipHull(i)];
		const double r = dist(i, j);
		float best = 0;
		for (int e = -18; e <= 18; ++e)
			for (int a = 0; a < 72; ++a) {
				const float el = e * 0.0872665f, yaw = a * 0.0872665f;
				const b3Vec3 u{std::cos(el) * std::sin(yaw), std::sin(el), std::cos(el) * std::cos(yaw)};
				float in = 0, all = 0;
				for (const ModuleDef& m : d.modules) {
					if (!AimedGun(m) || r > m.range) continue;
					all += m.damage * m.rate;
					if (b3Dot(u, m.facing) >= std::cos(m.arc)) in += m.damage * m.rate;
				}
				if (all > 0) best = std::max(best, in / all);
			}
		return best;
	}
	bool arcsKept(int i) {
		const HullDef& d = hulls[b.shipHull(i)];
		for (size_t m = 0; m < d.modules.size(); ++m)
			if (d.modules[m].type == ModuleType::Gun && b3Dot(b.gunDir(i, (int)m), d.modules[m].facing) < std::cos(d.modules[m].arc) - 0.01f) return false;
		return true;
	}
};

int main(int argc, char** argv) {
	fs::path data = "game/data/ships";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::string(argv[i]) == "--data") data = argv[i + 1];
	const std::vector<HullDef> hulls = LoadHulls(data);

	// --- Arcs in the designs --------------------------------------------------------------------
	{
		bool all = true, mirrored = false;
		for (const HullDef& h : hulls)
			for (const ModuleDef& m : h.modules)
				if (m.type == ModuleType::Gun && m.kind != WeaponKind::Missile && m.kind != WeaponKind::Em) all = all && m.arc < 3.1f;
		for (const ModuleDef& m : hulls[kCruiser].modules)
			if (m.name == "Broadside S") mirrored = m.facing.x < -0.9f;
		Check(all, "every aimed gun has a firing arc");
		Check(mirrored, "a mirrored mount faces the other way");
	}

	// --- A parked ship turns to bring its guns round ----------------------------------------------
	struct Case {
		int hull;
		Vec3 at;  // the enemy, from the ship, which starts with its nose along +z
		int seconds;
		const char* what;
	};
	const Case cases[] = {
		{kFighter, {0, 0, -1500}, 5, "a parked fighter turns round onto an enemy behind it"},
		{kFighter, {0, 1500, 0}, 5, "a parked fighter pitches up onto an enemy overhead"},
		{kCorvette, {0, 0, -3000}, 15, "a parked corvette turns its guns onto an enemy behind it"},
		{kFrigate, {1000, -5500, -1500}, 30, "a parked frigate turns its guns onto an enemy below and behind"},
		{kCruiser, {0, 0, -9000}, 90, "a parked cruiser turns its guns onto an enemy behind it"},
	};
	for (const Case& c : cases) {
		Scene s(hulls, true);
		int me = s.ship[0][c.hull], foe = s.ship[1][kCapital];
		s.b.placeShip(me, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.placeShip(foe, c.at, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.setHoldFire(foe, true);
		const float before = s.bearing(me, foe), most = s.possible(me, foe);
		bool arcs = true;
		float best = 0;
		for (int t = 0; t < 30 * c.seconds && !s.b.shipBroken(me); ++t) {
			s.b.step();
			arcs = arcs && s.arcsKept(me);
			best = std::max(best, s.bearing(me, foe));
		}
		std::printf("%s: firepower bearing %.0f%% -> %.0f%% of a possible %.0f%%, rounds %d\n", hulls[c.hull].role.c_str(), before * 100, best * 100, most * 100, (int)s.b.totals().roundsFired);
		Check(best >= 0.9f * most && best > before && arcs, c.what);
	}
	{
		Scene s(hulls, true);  // a fighter held tail-on cannot shoot over its shoulder
		int me = s.ship[0][kFighter], foe = s.ship[1][kCapital];
		s.b.setHoldFire(foe, true);
		s.b.placeShip(foe, Vec3{0, 0, -2500}, b3Quat_identity, b3Vec3{0, 0, 0});
		int fired = 0;
		for (int t = 0; t < 60; ++t) {
			s.b.placeShip(me, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
			s.b.step();
		}
		fired = (int)s.b.totals().roundsFired;
		Check(fired == 0, "fixed guns do not fire at what is behind the ship");
	}

	// --- Circling ---------------------------------------------------------------------------------
	struct Ring {
		int hull, seconds;
		float turns;
	};
	for (const Ring& c : {Ring{kFighter, 90, 1.0f}, Ring{kCorvette, 240, 0.8f}, Ring{kFrigate, 500, 0.6f}}) {
		Scene s(hulls, false);
		int me = s.ship[0][c.hull], foe = s.ship[1][kCruiser];
		const float gun = hulls[c.hull].fightRange;
		s.b.placeShip(foe, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.placeShip(me, Vec3{0, 0, -(0.9 * gun + 2500)}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.step();
		s.b.orderAttack(me, foe);
		double swept = 0, lo = 1e18, hi = 0, bear = 0;
		int n = 0;
		b3Vec3 last{0, 0, 0};
		for (int t = 0; t < 30 * c.seconds; ++t) {
			s.b.step();
			if (s.b.shipOrbiting(me) != foe) continue;
			ShipView v = s.b.shipView(me);
			b3Vec3 u = b3Normalize(b3Vec3{(float)v.position.x, (float)v.position.y, (float)v.position.z});
			if (n > 0) swept += std::acos(std::clamp(b3Dot(u, last), -1.0f, 1.0f));
			last = u;
			++n;
			if (n > 30 * 20) {  // settled
				lo = std::min(lo, s.dist(me, foe));
				hi = std::max(hi, s.dist(me, foe));
				bear += s.bearing(me, foe);
			}
		}
		const double turns = swept / 6.2831853, share = bear / std::max(1, n - 600);
		std::printf("%s circles: %.2f turns in %d s, %.1f to %.1f km off, %.0f%% of firepower bearing\n", hulls[c.hull].role.c_str(), turns, c.seconds,
					lo / 1000, hi / 1000, share * 100);
		Check(turns >= c.turns, "an attack order ends in a circle round the target, not a stop");
		Check(hi < 1.3 * lo && share > 0.75, "it keeps its distance and its guns on the target all the way round");
	}
	{
		// A rock on the ring: go the other way round rather than into it.
		MapDef map;
		map.asteroids.push_back(AsteroidDef{Vec3{7000, 0, 0}, 1500});
		Scene r(hulls, false, &map);
		int me = r.ship[0][kFrigate], foe = r.ship[1][kCruiser];
		r.b.placeShip(foe, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		r.b.placeShip(me, Vec3{0, 0, -8000}, b3Quat_identity, b3Vec3{0, 0, 0});
		r.b.step();
		r.b.orderAttack(me, foe);
		double near = 1e18;
		for (int t = 0; t < 30 * 600; ++t) {
			r.b.step();
			ShipView v = r.b.shipView(me);
			near = std::min(near, std::sqrt(std::pow(v.position.x - 7000, 2) + v.position.y * v.position.y + v.position.z * v.position.z) - 1500);
		}
		std::printf("rock on the ring: never closer than %.0f m to its surface, impacts %d\n", near, (int)r.b.totals().impacts);
		Check(near > 125 && r.b.totals().impacts == 0, "circling ships keep clear of rocks");
	}
	{
		Scene s(hulls, false);
		int me = s.ship[0][kFrigate], foe = s.ship[1][kCruiser];
		s.b.placeShip(foe, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.placeShip(me, Vec3{0, 0, -6000}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.step();
		s.b.orderAttack(me, foe);
		for (int t = 0; t < 30 * 20; ++t) s.b.step();
		const bool was = s.b.shipOrbiting(me) == foe;
		s.b.orderStop(me);
		for (int t = 0; t < 30 * 60; ++t) s.b.step();
		Check(was && s.b.shipOrbiting(me) < 0 && b3Length(s.b.shipView(me).velocity) < 1.0f, "a stop order ends the circle");
	}

	{
		// Painted by a lidar and shot at, a ship dodges on its thrusters and keeps its guns on.
		Scene s(hulls, true);
		int me = s.ship[0][kFrigate], foe = s.ship[1][kFrigate];
		s.b.placeShip(foe, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.placeShip(me, Vec3{0, 0, -7000}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.step();
		s.b.orderAttack(me, foe);
		double bear = 0;
		int n = 0, dodging = 0;
		for (int t = 0; t < 30 * 60 && !s.b.shipBroken(me) && !s.b.shipDerelict(me) && !s.b.shipBroken(foe) && !s.b.shipDerelict(foe); ++t) {
			s.b.step();
			if (t < 30 * 15) continue;
			++n;
			bear += s.bearing(me, foe);
			dodging += s.b.shipEvading(me);
		}
		std::printf("frigate duel: dodging %.0f%% of the time, %.0f%% of firepower bearing over %d s\n", 100.0 * dodging / std::max(n, 1), 100 * bear / std::max(n, 1), n / 30);
		Check(n > 60 && dodging > 0 && bear / n > 0.85, "a ship under fire dodges without swinging its guns off the target");
	}

	// --- Determinism ---------------------------------------------------------------------------------
	{
		auto run = [&](int workers) {
			Battle::Settings st;
			st.shipsPerSide = 20;
			st.debrisPieces = 2000;
			st.workers = workers;
			Battle b(st, hulls);
			for (int t = 0; t < 30 * 5; ++t) b.step();
			for (int i = 0; i < b.shipCount(); ++i) b.orderAttack(i, (i + b.shipCount() / 2) % b.shipCount());
			for (int t = 0; t < 30 * 90; ++t) b.step();
			return b.stateHash();
		};
		uint64_t h1 = run(1), h2 = run(1), h4 = run(4);
		std::printf("hashes %016llx %016llx %016llx\n", (unsigned long long)h1, (unsigned long long)h2, (unsigned long long)h4);
		Check(h1 == h2 && h1 == h4, "determinism: fleets circling IDENTICAL across repeats and workers");
	}

	std::printf("\n%s (%d failures)\n", g_failures ? "FIRING TEST FAIL" : "FIRING TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
