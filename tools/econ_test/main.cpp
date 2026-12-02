// Economy test: holds, scoops, mining rigs, depots, harvest and ferry loops, wreck salvage, blind
// gas nebulae, determinism. Runs on the E1 map (game/data/maps/e1.json). Exits non-zero on failure.
//
//   econ_test [--data game/data] [--verbose]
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
static bool g_verbose = false;
static void Check(bool ok, const char* what) {
	std::printf("%-66s %s\n", what, ok ? "PASS" : "FAIL");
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

static Battle::Settings Small(int workers = 2) {
	Battle::Settings s;
	s.workers = workers;
	s.shipsPerSide = 5;  // one of each combat hull
	s.harvesters = 2;
	s.drones = 2;
	s.transports = 1;
	s.autoFire = false;
	return s;
}

static int Find(const Battle& b, int side, const char* role, int nth = 0) {
	for (int i = 0; i < b.shipCount(); ++i)
		if (b.shipSide(i) == side && b.hulls()[b.shipHull(i)].role == role && nth-- == 0) return i;
	return -1;
}

static long long SidePool(const Battle& b, int side, int r) {
	long long t = 0;
	for (int i = 0; i < b.shipCount(); ++i)
		if (b.shipSide(i) == side) t += b.shipPool(i, r);
	return t;
}

static Vec3 Pos(const Battle& b, int ship) { return b.shipView(ship).position; }

static void Run(Battle& b, double seconds) {
	int ticks = (int)(seconds / Battle::kDt);
	for (int t = 0; t < ticks; ++t) b.step();
}

static long long Total(const Battle& b, int r) {  // every tonne of r in ships, rocks and wrecks
	long long t = 0;
	for (int i = 0; i < b.shipCount(); ++i) t += b.shipCargo(i, r) + b.shipPool(i, r);
	for (int k = 0; k < (int)b.asteroids().size(); ++k) t += b.asteroidReserve(k, r);
	return t;
}

static void Designs() {
	Battle b(Small(), g_hulls, &g_map);
	int h = Find(b, 0, "harvester"), cap = Find(b, 0, "capital"), cru = Find(b, 0, "cruiser"), d = Find(b, 0, "drone");
	int perSide = 0;
	for (int i = 0; i < b.shipCount(); ++i) perSide += b.shipSide(i) == 0;
	Check(perSide == 5 + 2 + 2 + 1, "support ships spawn beside the combat fleet, not in its mix");
	Check(h >= 0 && b.shipHoldCapacity(h) == 4000 && b.shipSystems(h).scoopRate == 40 && b.shipSystems(h).minerRate == 30,
		  "harvester: 4000 t hold, 40 t/s scoop, 30 t/s rig");
	Check(cap >= 0 && b.shipDepotCapacity(cap) == 200000 && cru >= 0 && b.shipDepotCapacity(cru) == 50000,
		  "depots: mothership 200 kt, flagship 50 kt of each resource");
	Check(d >= 0 && !b.shipLinked(d) == false, "drone found");
	Check(b.asteroidReserve(0, kMetal) == AsteroidMetal(g_map.asteroids[0].radius), "asteroid metal from its radius");

	// Cargo is mass: a full hold makes the harvester heavier and slower to accelerate.
	float empty = b.shipMass(h);
	b.setCargo(h, 1000, 3000);
	Check(std::fabs(b.shipMass(h) - (empty + 4.0e6f)) < 1.0e3f, "4000 t of cargo adds 4000 t to the harvester");
	b.setCargo(h, 0, 0);
	Check(b.shipMass(h) == empty, "and unloading takes it off again");
	// Accelerate both ways for 10 s and compare speeds.
	auto speedAfter = [&](long long metal) {
		Battle t(Small(), g_hulls, &g_map);
		int k = Find(t, 0, "harvester");
		t.setCargo(k, 0, metal);
		Vec3 p = Pos(t, k);
		t.orderMove(k, Vec3{p.x, p.y, p.z + 20000});
		Run(t, 10);
		b3Vec3 v = t.shipView(k).velocity;
		return b3Length(v);
	};
	float v0 = speedAfter(0), v1 = speedAfter(4000);
	if (g_verbose) std::printf("  speed after 10 s: empty %.1f m/s, full %.1f m/s\n", v0, v1);
	Check(v1 < 0.85f * v0, "a full harvester accelerates noticeably slower");
}

static uint64_t MiningRun(int workers, bool report) {
	Battle b(Small(workers), g_hulls, &g_map);
	b.step();  // the first sensor pass picks the motherships
	int mom = b.mothership(0);
	int h = Find(b, 0, "harvester");
	long long metal0 = Total(b, kMetal), gas0 = Total(b, kGas);
	b.orderHarvest(h, kMetal);
	Run(b, 2);
	SourceRef src = b.shipSource(h);
	bool rock = src.kind == SourceRef::Asteroid;
	double rockDist = rock ? Dist(b.asteroids()[src.index].center, Pos(b, mom)) : 0;
	long long reserve0 = rock ? b.asteroidReserve(src.index, kMetal) : 0;
	bool filled = false;
	double fullAt = -1;
	for (int s = 0; s < 900 && SidePool(b, 0, kMetal) < 8000; ++s) {
		Run(b, 1);
		if (!filled && b.shipCargo(h, kMetal) >= 4000) {
			filled = true;
			fullAt = b.time();
		}
	}
	if (report) {
		std::printf("  rock %.1f km from the mothership; hold full at %.0f s; depots %lld t of metal at %.0f s\n",
					rockDist / 1000, fullAt, SidePool(b, 0, kMetal), b.time());
		Check(rock && rockDist < 40000, "harvest metal: picks the nearest rock with metal");
		Check(filled, "harvester fills its hold at the rock");
		Check(SidePool(b, 0, kMetal) >= 8000, "harvest loop delivers two loads to the nearest depot");
		Check(rock && reserve0 - b.asteroidReserve(src.index, kMetal) >= 8000, "the rock's reserve goes down by what was mined");
		Check(Total(b, kMetal) == metal0, "metal is conserved (rocks + holds + depots)");
		Check(Total(b, kGas) <= gas0, "gas only leaves the books by leaking");
		Check(b.shipTask(h) == EconTask::Harvest, "the harvester keeps going round");
	}
	return b.stateHash();
}

static void Nebula() {
	Battle b(Small(), g_hulls, &g_map);
	b.step();
	int h = Find(b, 0, "harvester");
	const NebulaDef& home = b.nebulae()[0];
	Vec3 deep{home.center.x + 5000, home.center.y, home.center.z};  // 15 km inside a 20 km cloud
	b.placeShip(h, deep, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	Run(b, 1);
	b.orderHarvest(h, kGas);
	Run(b, 50);
	long long gas = b.shipCargo(h, kGas);
	if (g_verbose) std::printf("  gas after 50 s in the cloud: %lld t\n", gas);
	Check(gas >= 40 * 45 && gas <= 40 * 52, "a scoop deep in a gas nebula gathers 40 t/s");
	Check(!b.shipLinked(h), "the cloud cuts the uplink: the harvester is on its own");
	Run(b, 400);
	Check(SidePool(b, 0, kGas) >= 4000, "it brings a full load of gas out to the nearest depot by itself");

	// Blind: an enemy frigate 12 km inside the cloud is invisible to our frigate 5 km outside it,
	// although the open-space visual range is 40 km.
	Battle c(Small(), g_hulls, &g_map);
	int ours = Find(c, 0, "frigate"), theirs = Find(c, 1, "frigate");
	c.placeShip(ours, Vec3{home.center.x + 25000, 0, home.center.z}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	c.placeShip(theirs, Vec3{home.center.x + 8000, 0, home.center.z}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	Run(c, 1);
	// Only the capital ship's grav sensor (which ignores clouds) may feel it.
	Check(!(c.tracks(0)[theirs].bands & ~kSenseGrav), "a ship deep in a gas nebula is not seen from 17 km");
	c.placeShip(theirs, Vec3{home.center.x + 25000, 0, home.center.z + 15000}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	Run(c, 1);
	Check(c.tracks(0)[theirs].known, "the same ship in the open is seen at 15 km");
}

static void Wrecks() {
	Battle b(Small(), g_hulls, &g_map);
	int frig = Find(b, 1, "frigate");
	int h = Find(b, 0, "harvester");
	Vec3 at = Pos(b, h);
	b.placeShip(frig, Vec3{at.x, at.y, at.z + 3000}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	Run(b, 1);
	for (int k = 0; k < 4000 && !b.shipWrecked(frig); ++k) {
		Vec3 p = Pos(b, frig);
		b.fire(Vec3{p.x, p.y + 2000, p.z}, b3Vec3{0, -1, 0}, Shot{2000, 500});
		if (k % 50 == 0) b.step();
	}
	b.step();
	Check(b.shipWrecked(frig), "frigate wrecked");
	long long metal = 0, gas = 0;
	for (const Salvage& v : b.salvage())
		if (v.ship == frig) {
			metal += v.metal;
			gas += v.gas;
		}
	const double tonnes = b.hulls()[b.shipHull(frig)].mass / 1000.0;
	if (g_verbose) std::printf("  wreck: %lld t metal, %lld t gas from a %.0f t frigate\n", metal, gas, tonnes);
	Check(std::fabs(metal - tonnes * Battle::kSalvageMetalShare) < 10, "wreck sections hold a quarter of the ship's mass as metal");
	Check(gas > 0, "and some fresh gas");
	Run(b, Battle::kWreckGasHalfLife);
	long long gasLater = 0;
	for (const Salvage& v : b.salvage())
		if (v.ship == frig) gasLater += v.gas;
	if (g_verbose) std::printf("  wreck gas after one half-life: %lld t\n", gasLater);
	Check(gasLater > gas * 0.4 && gasLater < gas * 0.6, "wreck gas halves in five minutes");
	b.orderHarvest(h, kMetal, SourceRef{SourceRef::Wreck, 0});
	Run(b, 120);
	Check(b.shipCargo(h, kMetal) > 0 || b.shipPool(b.mothership(0), kMetal) > 0, "a harvester salvages metal from the wreck");
}

static void Ferry() {
	Battle b(Small(), g_hulls, &g_map);
	b.step();
	int mom = b.mothership(0), flag = Find(b, 0, "cruiser"), d = Find(b, 0, "drone");
	Vec3 m = Pos(b, mom);
	b.placeShip(flag, Vec3{m.x + 15000, m.y, m.z + 10000}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	b.setPool(mom, 6000, 6000);
	b.setPool(flag, 0, 0);
	b.orderFerry(d, mom, flag);
	int d2 = Find(b, 0, "drone", 1), barge = Find(b, 0, "transport");
	if (d2 >= 0) b.orderFerry(d2, mom, flag);
	if (barge >= 0) b.orderFerry(barge, mom, flag);
	Run(b, 600);
	Check(!b.shipWrecked(d) && (d2 < 0 || !b.shipWrecked(d2)) && !b.shipWrecked(barge) && b.totals().impacts == 0,
		  "carriers sharing a dock do not crash into each other");
	long long moved = b.shipPool(flag, kGas) + b.shipPool(flag, kMetal);
	if (g_verbose) std::printf("  drone moved %lld t to the flagship in 10 min\n", moved);
	Check(moved >= 4000, "a drone ferries resources from the mothership to the flagship");
	long long aboard = 0;
	for (int k : {d, d2, barge})
		if (k >= 0) aboard += b.shipCargo(k, kGas) + b.shipCargo(k, kMetal);
	Check(b.shipPool(mom, kGas) + b.shipPool(mom, kMetal) + moved + aboard == 12000,
		  "nothing is lost on the way");
	b.setPool(flag, 100, 200);
	bool ok = b.spend(flag, 50, 200), refused = !b.spend(flag, 60, 0);
	Check(ok && refused && b.shipPool(flag, kGas) == 50 && b.shipPool(flag, kMetal) == 0, "spend takes from a depot, all or nothing");
	b.setPool(flag, 0, 999999999);
	Check(b.shipPool(flag, kMetal) == 50000, "depots stop at their capacity");
}

// Production: yards, costs, the queue waiting for resources, a finished ship joining the battle.
static uint64_t Production(int workers, bool report) {
	Battle b(Small(workers), g_hulls, &g_map);
	int cap = Find(b, 0, "capital"), cru = Find(b, 0, "cruiser"), fri = Find(b, 0, "frigate");
	int hFri = -1, hCru = -1, hCap = -1;
	for (int k = 0; k < (int)b.hulls().size(); ++k) {
		const std::string& r = b.hulls()[k].role;
		if (r == "frigate") hFri = k;
		if (r == "cruiser") hCru = k;
		if (r == "capital") hCap = k;
	}
	Battle::BuildCost cf = b.buildCost(hFri), cc = b.buildCost(hCru);
	if (report) {
		Check(cf.metal == 3080 && cf.gas == 616, "frigate costs 3080 t metal and 616 t gas");
		Check(cc.metal > 5 * cf.metal && cc.metal < 12 * cf.metal, "a cruiser costs several frigates, not 76");
		Check(b.isYard(cap) && b.isYard(cru) && !b.isYard(fri), "the mothership and cruisers are yards, frigates are not");
		Check(b.canBuild(cap, hCru) && !b.canBuild(cru, hCru) && b.canBuild(cru, hFri) && !b.canBuild(cap, hCap),
			  "a yard builds hulls up to half its length; nobody builds a capital");
	}
	b.setPool(cap, 0, 0);
	int before = b.shipCount();
	int reserve0 = b.shipReserve(cap);
	bool queued = b.orderBuild(cap, hFri) && b.orderBuild(cap, hFri);
	Run(b, 3);
	if (report) Check(queued && b.buildWaiting(cap) && b.shipCount() == before, "with an empty depot the job waits");
	b.setPool(cap, 10000, 10000);
	Run(b, 2);
	if (report && g_verbose)
		std::printf("  pool %lld reserve %d -> %d\n", b.shipPool(cap, kMetal), reserve0, b.shipReserve(cap));
	if (report)
		Check(!b.buildWaiting(cap) && b.shipPool(cap, kMetal) == 10000 - cf.metal && std::abs(b.shipReserve(cap) - (reserve0 - cf.crew)) <= 5,
			  "then it is paid from the yard's depot and crewed from its reserve");
	int built = -1;
	Vec3 at{};
	for (int t = 0; t < (int)(90 / Battle::kDt) && built < 0; ++t) {
		b.step();
		for (const BattleEvent& e : b.events())
			if (e.type == BattleEvent::Built) built = e.ship, at = e.pos;
	}
	if (report) {
		Check(built == before && b.shipCount() == before + 1 && b.shipHull(built) == hFri && b.shipSide(built) == 0,
			  "the frigate is finished and joins the battle");
		double nearest = 1e18;
		for (int i = 0; i < before; ++i) nearest = std::min(nearest, Dist(Pos(b, i), at));
		Check(nearest > 200 && Dist(Pos(b, cap), at) < 5000, "it appears beside the yard, clear of other ships");
		Check(b.buildQueue(cap).size() == 1 && b.buildQueue(cap)[0].hull == hFri, "the yard moves on to the next job");
	}
	// It takes orders like any other ship.
	Run(b, 1);
	Vec3 p0 = Pos(b, built);
	b.orderMove(built, Vec3{p0.x + 3000, p0.y, p0.z});
	Run(b, 15);
	// Cancelling a paid job refunds it.
	long long m = b.shipPool(cap, kMetal);
	b.cancelBuild(cap, 0);
	if (report) {
		Check(b.shipLinked(built) && Pos(b, built).x > p0.x + 300, "the new ship is on the uplink and takes a move order");
		Check(b.buildQueue(cap).empty() && b.shipPool(cap, kMetal) == m + cf.metal, "cancelling a paid job refunds it");
		Check(b.totals().built == 1, "totals count the ship built");
	}
	return b.stateHash();
}

static fs::path g_data;

static void Scripted() {
	Battle b(Small(), g_hulls, &g_map);
	std::string err;
	bool ok = b.loadScript("harvester", ReadFile(g_data / "scripts" / "harvester.luau"), err);
	Check(ok, "harvester.luau compiles");
	if (!ok) std::printf("  %s\n", err.c_str());
	int h = Find(b, 0, "harvester");
	b.setShipScript(h, "harvester");
	Run(b, 3);
	Check(b.shipTask(h) == EconTask::Harvest, "harvester.luau: an idle harvester starts harvesting by itself");
	// An enemy frigate close by sends it home.
	int frig = Find(b, 1, "frigate");
	Vec3 p = Pos(b, h);
	b.placeShip(frig, Vec3{p.x + 6000, p.y, p.z}, b3Quat{{0, 0, 0}, 1}, b3Vec3{0, 0, 0});
	b.setCargo(h, 0, 500);
	b.orderStop(h);  // drop the running task so the script can act
	Run(b, 3);
	Check(b.shipTask(h) == EconTask::Unload, "harvester.luau: an enemy close by sends it to unload");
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
	Designs();
	uint64_t a = MiningRun(2, true);
	Nebula();
	Wrecks();
	Ferry();
	g_data = data;
	Scripted();
	uint64_t c = MiningRun(1, false);
	Check(a == c, "deterministic across worker counts");
	uint64_t p1 = Production(2, true), p2 = Production(1, false);
	Check(p1 == p2, "production is deterministic across worker counts");
	std::printf("%s\n", g_failures ? "ECON FAIL" : "ECON PASS");
	return g_failures ? 1 : 0;
}
