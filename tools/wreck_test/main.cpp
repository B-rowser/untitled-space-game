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
	s.tenders = 1;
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

// A disabled enemy (or own) frigate parked `gap` m off our tender, which has metal aboard.
struct Scene {
	Battle b;
	int tender, frig, mom;
	Scene(int side, double gap, double far = 0) : b(Small(), g_hulls, &g_map) {
		tender = Find(b, 0, "tender");
		frig = Find(b, side, "frigate");
		mom = b.mothership(0);
		b.step();
		mom = b.mothership(0);
		b.setCargo(tender, 0, 3000);
		b.setCargo(frig, 0, 0);
		Vec3 at = Pos(b, tender);
		if (far > 0) {  // well out of the mothership's reach
			Vec3 m = Pos(b, mom);
			at = Vec3{m.x, m.y + far, m.z};
			b.placeShip(tender, at, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
		}
		b.placeShip(frig, Vec3{at.x + gap, at.y, at.z}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
		Run(b, 1);
		Shoot(b, frig, Shot{2000, 500}, [&] { return b.shipWrecked(frig); });
	}
};

static void Repair() {
	Scene sc(0, 2000);
	Battle& b = sc.b;
	const HullDef& tdef = b.hulls()[b.shipHull(sc.tender)];
	Check(tdef.role == "tender" && b.shipSystems(sc.tender).repairRate == 40 && b.shipBerths(sc.tender) == 300 && b.shipReserve(sc.tender) == 150,
		  "tender: 40 HP/s repair bay, 300 berths, half full at the start");
	Check(b.shipDerelict(sc.frig), "our frigate is a derelict");
	float s0 = b.shipSystems(sc.frig).structure;
	b.orderRepair(sc.tender, sc.frig);
	Run(b, 60);
	float s1 = b.shipSystems(sc.frig).structure;
	if (g_verbose) std::printf("  structure %.0f -> %.0f, tender metal %lld\n", s0, s1, b.shipCargo(sc.tender, kMetal));
	Check(s1 > s0 + 500 && b.shipCargo(sc.tender, kMetal) < 3000, "the tender comes alongside and repairs the hull, paying in metal");
	Check(b.shipDerelict(sc.frig), "a repaired derelict still needs crew to run");
	Run(b, 400);
	const HullDef& fdef = b.hulls()[b.shipHull(sc.frig)];
	bool full = b.shipSystems(sc.frig).structure >= fdef.structureHP;
	for (size_t m = 0; m < fdef.modules.size(); ++m) full = full && b.shipSystems(sc.frig).hp[m] >= fdef.modules[m].hp;
	Check(full && b.shipJob(sc.tender) == Job::None, "structure, then modules, to full; then the job ends");

	// Recrew: the survivors are still aboard; the reserve tops it up and it runs again.
	int survivors = b.shipCrew(sc.frig), reserve = b.shipReserve(sc.tender);
	if (g_verbose) std::printf("  gap before recrew %.0f m\n", Dist(Pos(b, sc.frig), Pos(b, sc.tender)));
	b.orderRecrew(sc.tender, sc.frig);
	Run(b, 120);
	if (g_verbose) std::printf("  crew %d -> %d, tender reserve %d -> %d\n", survivors, b.shipCrew(sc.frig), reserve, b.shipReserve(sc.tender));
	Check(!b.shipDerelict(sc.frig) && !b.shipWrecked(sc.frig) && b.shipSide(sc.frig) == 0 && b.totals().revived == 1,
		  "recrewed from the tender's reserve, the frigate runs again");
	int used = reserve - b.shipReserve(sc.tender);
	Check(b.shipCrew(sc.frig) == fdef.crew && used >= fdef.crew - survivors && used <= fdef.crew - survivors + 5,
		  "crew moves from the reserve to a full complement");
	Check(b.playerCanCommand(sc.frig) && b.shipSystems(sc.frig).thrust > 0, "and takes orders and flies");
	b.orderMove(sc.frig, Vec3{Pos(b, sc.frig).x, Pos(b, sc.frig).y, Pos(b, sc.frig).z + 3000});
	Run(b, 20);
	Check(b.shipHasTarget(sc.frig) || Dist(Pos(b, sc.frig), Pos(b, sc.tender)) > 2500, "it moves under orders");
}

static void Capture() {
	Scene sc(1, 2000);
	Battle& b = sc.b;
	int enemySurvivors = b.shipCrew(sc.frig);
	b.orderRecrew(sc.tender, sc.frig);  // the tender patches the hull, takes prisoners, then crews it
	Run(b, 400);
	if (g_verbose) std::printf("  prisoners %ld (of %d survivors), side %d\n", b.totals().prisoners, enemySurvivors, b.shipSide(sc.frig));
	Check(b.totals().prisoners > 0 && b.totals().prisoners <= enemySurvivors, "enemy survivors are taken prisoner");
	Check(b.shipSide(sc.frig) == 0 && !b.shipDerelict(sc.frig) && b.totals().captured == 1, "an enemy derelict recrewed is captured: it joins our fleet");
}

static void Rescue() {
	Scene sc(0, 2000);
	Battle& b = sc.b;
	int survivors = b.shipCrew(sc.frig), reserve = b.shipReserve(sc.tender);
	b.orderRescue(sc.tender, sc.frig);
	Run(b, 60);
	// Survivors die off while the tender closes in (a minute's flight), so a few may be lost.
	Check(b.shipCrew(sc.frig) == 0 && b.shipReserve(sc.tender) == reserve + b.totals().rescued && b.totals().rescued >= survivors - 2,
		  "rescue: survivors off the derelict into the reserve");
	Check(b.shipDerelict(sc.frig), "the empty hull stays a derelict");
}

static void Tow() {
	Scene sc(0, 2000);
	Battle& b = sc.b;
	Vec3 start = Pos(b, sc.frig);
	Vec3 to{start.x, start.y, start.z + 8000};
	b.orderTow(sc.tender, sc.frig, to);
	bool attached = false;
	for (int t = 0; t < 30 * 600 && b.shipJob(sc.tender) != Job::None; ++t) {
		b.step();
		attached = attached || b.shipTowing(sc.tender) == sc.frig;
	}
	Vec3 end = Pos(b, sc.frig);
	if (g_verbose) std::printf("  towed %.0f m, %.0f m from the drop point\n", Dist(start, end), Dist(end, to));
	Check(attached, "the tender takes the derelict in tow");
	Check(b.shipJob(sc.tender) == Job::None && Dist(end, to) < 1500, "and hauls it to the drop point");
	Check(b.shipTowing(sc.tender) < 0 && b.shipTowedBy(sc.frig) < 0, "then lets it go");
}

static void Refurbish() {
	Scene sc(1, 2000, 15000);
	Battle& b = sc.b;
	b.setPool(sc.mom, 0, 50000);
	b.orderRefurbish(sc.tender, sc.frig, sc.mom);
	for (int t = 0; t < 30 * 1200 && (b.shipDerelict(sc.frig) || b.shipYardWork(sc.frig) != YardWork::None); ++t) b.step();
	const HullDef& fdef = b.hulls()[b.shipHull(sc.frig)];
	Check(b.totals().revived == 1, "(it was towed in from 15 km)");
	if (g_verbose) std::printf("  refurbished by %.0f s: side %d crew %d structure %.0f\n", b.time(), b.shipSide(sc.frig), b.shipCrew(sc.frig), b.shipSystems(sc.frig).structure);
	Check(b.shipSide(sc.frig) == 0 && !b.shipDerelict(sc.frig), "refurbish: towed to the mothership, repaired and recrewed: it is ours");
	Check(b.shipSystems(sc.frig).structure >= fdef.structureHP && b.shipCrew(sc.frig) == fdef.crew, "to full structure and crew");
	Check(b.shipPool(sc.mom, kMetal) < 50000, "the yard paid for it in metal");
}

static void Recycle() {
	Scene sc(1, 2000, 15000);
	Battle& b = sc.b;
	b.setPool(sc.mom, 0, 0);
	const double tonnes = b.hulls()[b.shipHull(sc.frig)].mass / 1000.0;
	long long salvage = b.salvage()[b.shipSalvage(sc.frig)].metal;
	b.orderRecycle(sc.tender, sc.frig, sc.mom);
	if (g_verbose) std::printf("  recycle: job %d yard %d broken %d\n", (int)b.shipJob(sc.tender), b.shipYard(sc.frig), b.shipBroken(sc.frig));
	for (int t = 0; t < 30 * 1200 && !b.shipBroken(sc.frig); ++t) {
		b.step();
		if (g_verbose && t % (30 * 60) == 0)
			std::printf("  t %.0f job %d towing %d yard %d work %d gap to mom %.0f\n", b.time(), (int)b.shipJob(sc.tender), b.shipTowing(sc.tender),
						b.shipYard(sc.frig), (int)b.shipYardWork(sc.frig), Dist(Pos(b, sc.frig), Pos(b, sc.mom)));
	}
	long long metal = b.shipPool(sc.mom, kMetal);
	if (g_verbose) std::printf("  recycled by %.0f s: %lld t metal (field salvage was %lld t)\n", b.time(), metal, salvage);
	Check(b.shipBroken(sc.frig) && b.totals().recycled == 1 && b.totals().brokenUp == 0, "recycle: taken apart at the yard, no debris");
	Check(std::llabs(metal - (salvage + (long long)(Battle::kRecycleExtra * tonnes))) < 3, "recycling gives the salvage plus a quarter of the mass in metal");
}

static void Training() {
	Battle b(Small(), g_hulls, &g_map);
	int mom = Find(b, 0, "capital");
	b.setReserve(mom, 0);
	Run(b, 120);
	Check(b.shipBerths(mom) == 3000 && b.shipReserve(mom) == 60, "the mothership trains 30 new crew a minute into its reserve");
}

static void AutoRepair() {
	Battle b(Small(), g_hulls, &g_map);
	b.step();
	int mom = b.mothership(0), cor = Find(b, 0, "corvette");
	b.setPool(mom, 0, 10000);
	Vec3 m = Pos(b, mom);
	b.placeShip(cor, Vec3{m.x + 3500, m.y, m.z}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	Run(b, 1);
	Shoot(b, cor, Shot{200, 500}, [&] { return b.shipSystems(cor).structure < 400; });
	float s0 = b.shipSystems(cor).structure;
	Run(b, 5);
	Check(!b.shipWrecked(cor) && b.shipSystems(cor).structure > s0 + 100, "the mothership's yard mends friendly ships in reach by itself");
}

// The Mender's unit script (game/data/scripts/tender.luau) recrews a nearby derelict by itself.
static fs::path g_data;
static void Script() {
	Scene sc(0, 3000);
	Battle& b = sc.b;
	std::string err;
	bool loaded = b.loadScript("tender", ReadFile(g_data / "scripts" / "tender.luau"), err);
	if (!err.empty()) std::printf("  %s\n", err.c_str());
	Check(loaded && b.setShipScript(sc.tender, "tender"), "tender.luau loads");
	for (int t = 0; t < 30 * 300 && b.shipDerelict(sc.frig); ++t) b.step();
	for (const ScriptMessage& m : b.scriptMessages())
		if (m.error) std::printf("  script error: %s\n", m.text.c_str());
	Check(!b.shipDerelict(sc.frig) && b.shipSide(sc.frig) == 0, "the tender's script recrews a derelict nearby on its own");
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
	for (const char* id : {"fighter", "corvette", "frigate", "cruiser", "capital", "drone", "harvester", "transport", "tender"}) {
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
	Repair();
	Capture();
	Rescue();
	Tow();
	Refurbish();
	Recycle();
	Training();
	AutoRepair();
	g_data = data;
	Script();
	uint64_t a = Replay(), c = Replay();
	Check(a == c, "a battle with derelicts replays identically");
	std::printf("%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
