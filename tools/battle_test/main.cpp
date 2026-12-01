// Battle test: two fleets close on each other with default fire control. Reports rounds, hits,
// kills, wreck pieces and tick cost, checks that wrecks went into the debris catalogue tagged
// with their ship, and that the whole fight is deterministic. Exits non-zero on failure.
//
//   battle_test [--data game/data/ships] [--ships N] [--seconds S] [--debris N]
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "usg/battle.h"

using namespace usg;

static int g_failures = 0;
static void Check(bool ok, const char* what) {
	std::printf("%-58s %s\n", what, ok ? "PASS" : "FAIL");
	if (!ok) ++g_failures;
}

static std::vector<HullDef> LoadHulls(const std::string& dir) {
	std::vector<HullDef> out;
	for (const char* id : {"fighter", "corvette", "frigate", "cruiser", "capital"}) {
		std::ifstream f(std::filesystem::path(dir) / (std::string(id) + ".json"));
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

struct Outcome {
	uint64_t hash;
	Battle::Totals totals;
	int lost[2] = {0, 0};
	double meanMs = 0, maxMs = 0;
	size_t taggedPieces = 0;
	size_t peakRounds = 0;
};

static Outcome Run(const std::vector<HullDef>& hulls, int workers, int ships, double seconds, int debris) {
	Battle::Settings s;
	s.workers = workers;
	s.shipsPerSide = ships;
	s.debrisPieces = debris;
	Battle b(s, hulls);
	// Both fleets advance to the middle, keeping their spread.
	for (int i = 0; i < b.shipCount(); ++i) {
		Vec3 p = b.shipView(i).position;
		b.orderMove(i, Vec3{p.x, p.y, p.z * 0.15});
	}
	Outcome o;
	int ticks = (int)(seconds * 30);
	for (int t = 0; t < ticks; ++t) {
		b.step();
		o.meanMs += b.lastStepMs();
		o.maxMs = std::max(o.maxMs, b.lastStepMs());
		o.peakRounds = std::max(o.peakRounds, b.projectiles().size());
	}
	o.meanMs /= ticks;
	o.hash = b.stateHash();
	o.totals = b.totals();
	for (int i = 0; i < b.shipCount(); ++i)
		if (b.shipWrecked(i)) o.lost[b.shipSide(i)]++;
	for (size_t id = 0; id < b.debris().size(); ++id)
		if (b.debris().record((uint32_t)id).sourceShip != UINT32_MAX) {
			uint32_t src = b.debris().record((uint32_t)id).sourceShip;
			if ((int)src < b.shipCount() && b.shipWrecked((int)src)) ++o.taggedPieces;
		}
	return o;
}

int main(int argc, char** argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	std::string dir = "game/data/ships";
	int ships = 40, debris = 20000;
	double seconds = 120;
	for (int i = 1; i + 1 < argc; ++i) {
		std::string a = argv[i];
		if (a == "--data") dir = argv[++i];
		else if (a == "--ships") ships = std::atoi(argv[++i]);
		else if (a == "--seconds") seconds = std::atof(argv[++i]);
		else if (a == "--debris") debris = std::atoi(argv[++i]);
	}
	std::vector<HullDef> hulls = LoadHulls(dir);

	Outcome a = Run(hulls, 4, ships, seconds, debris);
	const Battle::Totals& t = a.totals;
	std::printf("%d ships per side, %.0f s: rounds %ld, hits %ld (%.0f%%), penetrations %ld\n", ships, seconds, t.roundsFired, t.hits,
				t.roundsFired ? 100.0 * t.hits / t.roundsFired : 0.0, t.penetrations);
	std::printf("destroyed: side 0 lost %d, side 1 lost %d; wreck pieces %ld (tagged %zu); peak rounds in flight %zu\n", a.lost[0],
				a.lost[1], t.wreckPieces, a.taggedPieces, a.peakRounds);
	std::printf("tick cost: mean %.2f ms, max %.2f ms\n\n", a.meanMs, a.maxMs);

	Check(t.roundsFired > 0 && t.hits > 0 && t.penetrations > 0, "fleets fire and hit each other");
	Check(t.shipsDestroyed > 0, "ships are destroyed");
	Check(t.wreckPieces > 0 && a.taggedPieces == (size_t)t.wreckPieces, "every wreck piece is in the catalogue, tagged with its ship");

	Outcome b = Run(hulls, 4, ships, seconds, debris), c = Run(hulls, 1, ships, seconds, debris);
	std::printf("hashes %016llx %016llx %016llx\n", (unsigned long long)a.hash, (unsigned long long)b.hash, (unsigned long long)c.hash);
	Check(a.hash == b.hash && a.hash == c.hash, "determinism: battle IDENTICAL across repeats and workers");

	std::printf("\n%s (%d failures)\n", g_failures ? "BATTLE TEST FAIL" : "BATTLE TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
