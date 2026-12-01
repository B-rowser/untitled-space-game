// Wreck test (docs/wrecks.md): disabled ships stay as derelicts that keep their modules, crew and
// cargo; overkill and further damage break them up; fighters always break up; crew casualties and
// survivors; salvaging and attacking a derelict; determinism. Runs on the E1 map. Exits non-zero
// on failure.
//
//   wreck_test [--data game/data] [--verbose]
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
static bool g_verbose = false;
static void Check(bool ok, const char* what) {
	std::printf("%-70s %s\n", what, ok ? "PASS" : "FAIL");
	if (!ok) ++g_failures;
}

static std::string ReadFile(const fs::path& p) {
	std::ifstream f(p);
	std::stringstream ss;
	ss << f.rdbuf();
	return ss.str();
}

static double Dist(const Vec3& a, const Vec3& b) {
	return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

static std::vector<HullDef> g_hulls;
static MapDef g_map;

static Battle::Settings Small() {
	Battle::Settings s;
	s.workers = 2;
	s.shipsPerSide = 5;  // one of each combat hull
	s.harvesters = 1;
	s.autoFire = false;
	return s;
}

static int Find(const Battle& b, int side, const char* role) {
	for (int i = 0; i < b.shipCount(); ++i)
		if (b.shipSide(i) == side && b.hulls()[b.shipHull(i)].role == role) return i;
	return -1;
}

static Vec3 Pos(const Battle& b, int ship) { return b.shipView(ship).position; }

static void Run(Battle& b, double seconds) {
	int ticks = (int)(seconds / Battle::kDt);
	for (int t = 0; t < ticks; ++t) b.step();
}

// Shoot straight down through the ship until `done` (at most `max` shots).
template <class F>
static int Shoot(Battle& b, int ship, const Shot& shot, F done, int max = 4000) {
	int shots = 0;
	for (; shots < max && !done(); ++shots) {
		Vec3 p = Pos(b, ship);
		b.fire(Vec3{p.x, p.y + 2000, p.z}, b3Vec3{0, -1, 0}, shot);
		if (shots % 20 == 0) b.step();
	}
	b.step();
	return shots;
}

static void Derelict() {
	Battle b(Small(), g_hulls, &g_map);
	const int frig = Find(b, 1, "frigate");
	const HullDef& def = b.hulls()[b.shipHull(frig)];
	Check(b.shipCrew(frig) == def.crew && def.crew == 60, "a frigate starts with its full crew of 60");
	b.setCargo(frig, 0, 0);
	Vec3 open = Pos(b, Find(b, 0, "harvester"));
	b.placeShip(frig, Vec3{open.x, open.y, open.z + 3000}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	Run(b, 1);

	Shoot(b, frig, Shot{2000, 500}, [&] { return b.shipWrecked(frig); });
	Check(b.shipWrecked(frig) && b.shipDerelict(frig) && !b.shipBroken(frig), "structure at zero: the frigate is a derelict, not debris");
	Check(b.totals().derelicts == 1 && b.totals().brokenUp == 0 && b.totals().shipsDestroyed == 1, "counted as destroyed, not broken up");
	const ShipSystems& sys = b.shipSystems(frig);
	int damaged = 0;
	for (size_t m = 0; m < sys.hp.size(); ++m) damaged += sys.hp[m] < def.modules[m].hp;
	Check(damaged > 0 && sys.hp.size() == def.modules.size(), "it keeps its per-module damage record");
	int crew = b.shipCrew(frig);
	if (g_verbose) std::printf("  survivors aboard: %d of %d; %d modules damaged\n", crew, def.crew, damaged);
	Check(crew > 0 && crew < def.crew, "some crew were killed, the rest survive aboard");
	Check(b.shipSalvage(frig) >= 0 && b.salvage()[b.shipSalvage(frig)].metal > 0, "the whole hull is a salvage source");
	Check(!b.playerCanCommand(frig) && b.shipSystems(frig).thrust == 0, "a derelict cannot be commanded or fly");

	// It drifts: give it a push and it keeps going.
	Vec3 p0 = Pos(b, frig);
	b.placeShip(frig, p0, b3Quat{{0, 0, 0}, 1}, b3Vec3{5, 0, 0});
	Run(b, 10);
	Vec3 p1 = Pos(b, frig);
	Check(std::fabs(p1.x - p0.x - 50) < 2 && b.shipView(frig).velocity.x > 4.9f, "it drifts at constant velocity (zero g, no autopilot)");

	// Survivors die off with nothing aboard working: about half in ten minutes.
	crew = b.shipCrew(frig);
	Run(b, 600);
	int later = b.shipCrew(frig);
	if (g_verbose) std::printf("  survivors after ten minutes: %d (from %d)\n", later, crew);
	Check(later >= crew * 0.4 && later <= crew * 0.6 + 1, "survivors on a derelict halve in ten minutes");

	// More damage breaks it up into sections that take its salvage.
	long long metal = b.salvage()[b.shipSalvage(frig)].metal;
	int sal = b.shipSalvage(frig);
	Shoot(b, frig, Shot{2000, 500}, [&] { return b.shipBroken(frig); });
	Check(b.shipBroken(frig) && !b.shipDerelict(frig) && b.shipCrew(frig) == 0, "shooting the derelict breaks it up; everyone aboard is lost");
	long long sections = 0;
	int pieces = 0;
	for (const Salvage& v : b.salvage())
		if (v.ship == frig && v.debris != Battle::kNoDebris) sections += v.metal, ++pieces;
	if (g_verbose) std::printf("  derelict metal %lld t, sections %lld t in %d pieces\n", metal, sections, pieces);
	Check(pieces > 0 && std::llabs(sections - metal) <= pieces && b.salvage()[sal].metal == 0,
		  "its remaining salvage moves into the wreck sections");
	Check(b.totals().brokenUp == 1 && b.totals().shipsDestroyed == 1, "a derelict breaking up is not a second kill");
}

static void Overkill() {
	Battle b(Small(), g_hulls, &g_map);
	const int cru = Find(b, 1, "cruiser"), fighter = Find(b, 1, "fighter");
	const HullDef& def = b.hulls()[b.shipHull(cru)];
	Vec3 open = Pos(b, Find(b, 0, "harvester"));
	b.placeShip(cru, Vec3{open.x, open.y, open.z + 6000}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	b.placeShip(fighter, Vec3{open.x + 3000, open.y, open.z + 6000}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	Run(b, 1);
	// One blow worth one and a half times the structure: straight to debris.
	float dmg = def.structureHP * (1 + kWreckIntegrity) / 0.15f + 10;
	Shoot(b, cru, Shot{dmg, 5000}, [&] { return b.shipWrecked(cru); });
	Check(b.shipBroken(cru) && b.totals().derelicts == 0, "overkill breaks a ship up at once");
	Shoot(b, fighter, Shot{100, 500}, [&] { return b.shipWrecked(fighter); });
	Check(b.shipBroken(fighter), "fighters always break up");
}

static void Salvage_() {
	Battle b(Small(), g_hulls, &g_map);
	const int frig = Find(b, 1, "frigate"), h = Find(b, 0, "harvester");
	b.setCargo(frig, 0, 0);
	Vec3 at = Pos(b, h);
	b.placeShip(frig, Vec3{at.x, at.y, at.z + 3000}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	Run(b, 1);
	Shoot(b, frig, Shot{2000, 500}, [&] { return b.shipWrecked(frig); });
	const int sal = b.shipSalvage(frig);
	const long long before = b.salvage()[sal].metal;
	b.orderHarvest(h, kMetal, SourceRef{SourceRef::Wreck, sal});
	Run(b, 120);
	long long after = b.salvage()[sal].metal;
	if (g_verbose) std::printf("  derelict metal %lld -> %lld t\n", before, after);
	Check(after < before && b.shipDerelict(frig), "a harvester strips metal off a derelict");
	Check(Dist(Pos(b, h), Pos(b, frig)) < 3000, "the harvester parks by the derelict's hull");
}

static void AttackWreck() {
	Battle::Settings st = Small();
	st.autoFire = true;
	Battle b(st, g_hulls, &g_map);
	const int frig = Find(b, 1, "frigate"), mine = Find(b, 0, "frigate");
	Vec3 at = Pos(b, mine);
	b.placeShip(frig, Vec3{at.x, at.y, at.z + 2500}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	b.setFireAtWill(mine, false);
	Shoot(b, frig, Shot{2000, 500}, [&] { return b.shipWrecked(frig); });
	Check(b.shipDerelict(frig), "enemy frigate disabled");
	b.orderAttack(mine, frig);
	Check(b.shipAttackTarget(mine) == frig, "an attack order can target a derelict (to deny salvage)");
	for (int t = 0; t < 30 * 240 && !b.shipBroken(frig); ++t) b.step();
	Check(b.shipBroken(frig), "the guns break the derelict up");
}

static uint64_t Replay() {
	Battle::Settings st = Small();
	st.autoFire = true;
	st.shipsPerSide = 12;
	st.fleetGap = 6000;
	st.debrisPieces = 2000;
	Battle b(st, g_hulls);  // open space, fleets close together
	Run(b, 180);
	if (g_verbose)
		std::printf("  replay: destroyed %ld, derelicts %ld, broken up %ld, crew lost %ld\n", b.totals().shipsDestroyed,
					b.totals().derelicts, b.totals().brokenUp, b.totals().crewLost);
	Check(b.totals().derelicts > 0, "replay: a real fight leaves derelicts");
	return b.stateHash();
}

int main(int argc, char** argv) {
	fs::path data = "game/data";
	for (int i = 1; i < argc; ++i) {
		if (std::string(argv[i]) == "--data" && i + 1 < argc) data = argv[++i];
		if (std::string(argv[i]) == "--verbose") g_verbose = true;
	}
	for (const char* id : {"fighter", "corvette", "frigate", "cruiser", "capital", "drone", "harvester", "transport"}) {
		HullDef d;
		std::string err;
		if (!ParseHullDef(ReadFile(data / "ships" / (std::string(id) + ".json")), id, d, err)) {
			std::printf("load error: %s\n", err.c_str());
			return 2;
		}
		g_hulls.push_back(std::move(d));
	}
	std::string err;
	if (!ParseMapDef(ReadFile(data / "maps" / "e1.json"), g_map, err)) {
		std::printf("map error: %s\n", err.c_str());
		return 2;
	}
	Derelict();
	Overkill();
	Salvage_();
	AttackWreck();
	uint64_t a = Replay(), c = Replay();
	Check(a == c, "a battle with derelicts replays identically");
	std::printf("%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
