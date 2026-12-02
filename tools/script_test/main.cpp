// Script test: the Luau sandbox (errors, budget, no clock, seeded random), hot reload with unit
// memory kept, player orders outranking scripts, and a whole battle run by the default script,
// deterministic across repeats and worker counts. Exits non-zero on failure.
//
//   script_test [--data game/data]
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

static std::string ReadFile(const fs::path& p) {
	std::ifstream f(p);
	std::stringstream ss;
	ss << f.rdbuf();
	return ss.str();
}

static std::vector<HullDef> LoadHulls(const fs::path& dir) {
	std::vector<HullDef> out;
	for (const char* id : {"fighter", "corvette", "frigate", "cruiser", "capital"}) {
		HullDef d;
		std::string err;
		if (!ParseHullDef(ReadFile(dir / (std::string(id) + ".json")), id, d, err)) {
			std::printf("load error: %s\n", err.c_str());
			std::exit(2);
		}
		out.push_back(std::move(d));
	}
	return out;
}

static bool HasMessage(const Battle& b, const char* needle, bool error) {
	for (const ScriptMessage& m : b.scriptMessages())
		if (m.error == error && m.text.find(needle) != std::string::npos) return true;
	return false;
}

int main(int argc, char** argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	fs::path data = "game/data";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::string(argv[i]) == "--data") data = argv[++i];
	std::vector<HullDef> hulls = LoadHulls(data / "ships");
	std::string defaultSrc = ReadFile(data / "scripts" / "default.luau");

	Battle::Settings small;
	small.shipsPerSide = 10;
	small.debrisPieces = 1000;
	small.thinkEvery = 1;  // every ship thinks every tick, to make the checks quick
	small.autoFire = false;

	// --- sandbox -------------------------------------------------------------------------------
	{
		Battle b(small, hulls);
		std::string err;
		Check(!b.loadScript("bad", "function think(me, world) return 1 +", err) && !err.empty(), "syntax error is reported, not loaded");
		Check(!b.loadScript("nothink", "local x = 1", err) && err.find("think") != std::string::npos, "script without think() is rejected");
		Check(b.loadScript("spin", "function think(me, world) while true do end end", err), "infinite loop script loads");
		Check(b.loadScript("clock", "function think(me, world) log(os.time()) end", err), "script touching os loads");
		Check(b.loadScript("rand", "function think(me, world) log(math.random(1, 1000000)) end", err), "script using math.random loads");
		b.setShipScript(0, "spin");
		b.setShipScript(1, "clock");
		b.setShipScript(2, "rand");
		b.step();
		Check(HasMessage(b, "budget", true), "infinite loop stopped by the instruction budget");
		Check(HasMessage(b, "os", true) || HasMessage(b, "nil", true), "os library is not available");
		std::string r1;
		for (const ScriptMessage& m : b.scriptMessages())
			if (m.ship == 2) r1 = m.text;
		Battle b2(small, hulls);
		b2.loadScript("rand", "function think(me, world) log(math.random(1, 1000000)) end", err);
		b2.setShipScript(2, "rand");
		b2.step();
		std::string r2;
		for (const ScriptMessage& m : b2.scriptMessages())
			if (m.ship == 2) r2 = m.text;
		Check(!r1.empty() && r1 == r2, "math.random is seeded by the battle (same value both runs)");
		b.step();
		Check(b.tick() == 2, "battle keeps running after script errors");
	}

	// --- hot reload keeps memory -----------------------------------------------------------------
	{
		Battle b(small, hulls);
		std::string err;
		const char* v1 = "function think(me, world) me.memory.n = (me.memory.n or 0) + 1 log('v1', me.memory.n) end";
		const char* v2 = "function think(me, world) me.memory.n = (me.memory.n or 0) + 1 log('v2', me.memory.n) end";
		b.loadScript("unit", v1, err);
		b.setShipScript(0, "unit");
		b.step();
		b.step();
		bool v1ok = HasMessage(b, "v1 2", false);
		std::string bad;
		bool rejected = !b.loadScript("unit", "function think(", bad);
		b.step();
		bool stillV1 = HasMessage(b, "v1 3", false);
		b.loadScript("unit", v2, err);
		b.step();
		Check(v1ok && rejected && stillV1, "a broken reload is rejected and the old version keeps running");
		Check(HasMessage(b, "v2 4", false), "hot reload swaps the script and keeps unit memory");
	}

	// --- player order outranks the script ----------------------------------------------------------
	{
		Battle::Settings s = small;
		s.thinkEvery = 10;
		Battle b(s, hulls);
		std::string err;
		b.loadScript("wander", "function think(me, world) move(me.x + 5000, me.y, me.z) end", err);
		int ship = -1;
		for (int i = 0; i < b.shipCount(); ++i)
			if (b.shipSide(i) == 0 && b.shipHull(i) == 2) ship = i;
		b.setShipScript(ship, "wander");
		Vec3 p0 = b.shipView(ship).position;
		Vec3 goal = {p0.x - 800, p0.y, p0.z + 800};
		b.orderMove(ship, goal);
		for (int t = 0; t < 30 * 40 && b.shipHasPlayerOrder(ship); ++t) b.step();
		Vec3 p1 = b.shipView(ship).position;
		double miss = std::hypot(p1.x - goal.x, p1.z - goal.z);
		std::printf("player order: arrived %.1f m from the goal\n", miss);
		Check(!b.shipHasPlayerOrder(ship) && miss < 100, "player move order wins, then hands back to the script");
		for (int t = 0; t < 30 * 10; ++t) b.step();
		Check(b.shipView(ship).position.x > p1.x + 100, "script steers again after arrival");
	}

	// --- approach and hide from a script -------------------------------------------------------
	{
		Battle::Settings s = small;
		s.thinkEvery = 10;
		MapDef map;
		map.asteroids.push_back(AsteroidDef{Vec3{0, 0, 30000}, 3000});
		Battle b(s, hulls, &map);
		std::string err;
		bool ok = b.loadScript("runner", "function think(me, world) local t = world.tracks[1] if t then approach(t.id) end end", err);
		ok = ok && b.loadScript("hider", "function think(me, world) hide() run_cold(true) end", err);
		int a = -1, h = -1, e = -1;
		for (int i = 0; i < b.shipCount(); ++i) {
			if (b.shipSide(i) == 0 && b.shipHull(i) == 2) a = i;
			if (b.shipSide(i) == 0 && b.shipHull(i) == 1) h = i;
			if (b.shipSide(i) == 1 && b.shipHull(i) == 4) e = i;
		}
		for (int i = 0; i < b.shipCount(); ++i) {
			b.setShipScript(i, "");
			b.placeShip(i, Vec3{(b.shipSide(i) ? 1 : -1) * 8.0e5, 0, i * 20000.0}, b3Quat_identity, b3Vec3{0, 0, 0});
		}
		b.placeShip(a, Vec3{0, 5000, -40000}, b3Quat_identity, b3Vec3{0, 0, 0});
		b.placeShip(h, Vec3{6000, 0, 24000}, b3Quat_identity, b3Vec3{0, 0, 0});
		b.placeShip(e, Vec3{0, 0, 90000}, b3Quat_identity, b3Vec3{0, 0, 0});
		b.setShipScript(a, "runner");
		b.setShipScript(h, "hider");
		for (int t = 0; t < 30 * 20; ++t) b.step();
		bool flying = b.shipFlyPast(a) && !b.shipHasPlayerOrder(a);
		for (int t = 0; t < 30 * 200; ++t) b.step();
		Vec3 hp = b.shipView(h).position, ap = b.shipView(a).position;
		std::printf("script approach: fly-past %d, runner at z %.1f km; script hide: hider %.1f km behind the rock\n", (int)flying,
					ap.z / 1000, (30000 - hp.z) / 1000);
		Check(ok && flying, "a script's approach(id) is an attack run (flying past when long)");
		Check(b.shipHiding(h) && hp.z < 27000 && std::hypot(hp.x, hp.y) < 600, "a script's hide() gets the ship behind a rock");
	}

	// --- a scripted battle ---------------------------------------------------------------------
	auto run = [&](int workers, bool print) {
		Battle::Settings s;
		s.workers = workers;
		s.shipsPerSide = 40;
		s.debrisPieces = 20000;
		Battle b(s, hulls);
		std::string err;
		if (!b.loadScript("default", defaultSrc, err)) {
			std::printf("default.luau: %s\n", err.c_str());
			std::exit(2);
		}
		for (int i = 0; i < b.shipCount(); ++i) b.setShipScript(i, "default");
		int errors = 0, worstCost = 0;
		double ms = 0;
		for (int t = 0; t < 30 * 120; ++t) {
			b.step();
			ms += b.lastStepMs();
			worstCost = std::max(worstCost, b.lastScriptCost());
			for (const ScriptMessage& m : b.scriptMessages())
				if (m.error) {
					if (errors++ < 3) std::printf("script error (ship %d): %s\n", m.ship, m.text.c_str());
				}
		}
		if (print) {
			const Battle::Totals& t = b.totals();
			std::printf("scripted 40 v 40, 120 s: rounds %ld, hits %ld, destroyed %ld; mean tick %.2f ms; worst script cost %d of %d\n",
						t.roundsFired, t.hits, t.shipsDestroyed, ms / 3600, worstCost, s.scriptBudget);
			Check(errors == 0, "default script runs without errors");
			Check(t.shipsDestroyed > 0, "scripted fleets close in and fight with no player orders");
		}
		return b.stateHash();
	};
	uint64_t a = run(4, true), b = run(4, false), c = run(1, false);
	std::printf("hashes %016llx %016llx %016llx\n", (unsigned long long)a, (unsigned long long)b, (unsigned long long)c);
	Check(a == b && a == c, "determinism: scripted battle IDENTICAL across repeats and workers");

	std::printf("\n%s (%d failures)\n", g_failures ? "SCRIPT TEST FAIL" : "SCRIPT TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
