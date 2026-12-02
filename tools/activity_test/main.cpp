// Activity levels test (docs/scale.md): hot, warm and cold ships in one world. Checks the
// classification, that a fight where everyone is hot is bit-identical with activity levels on or
// off, determinism across worker counts, and what it saves with most of the fleet out of contact.
//
//   activity_test [--data game/data/ships]
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "usg/battle.h"

using namespace usg;
namespace fs = std::filesystem;
using A = Battle::Activity;

static int g_failures = 0;
static void Check(bool ok, const char* what) {
	std::printf("%-66s %s\n", what, ok ? "PASS" : "FAIL");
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

static Battle::Settings Make(int ships, int workers, bool activity) {
	Battle::Settings s;
	s.shipsPerSide = ships;
	s.workers = workers;
	s.debrisPieces = 2000;
	s.activity = activity;
	return s;
}

static void Run(Battle& b, double seconds) {
	for (int t = 0; t < (int)(seconds / Battle::kDt); ++t) b.step();
}

static int Count(const Battle& b, A a, int side = -1) {
	int k = 0;
	for (int i = 0; i < b.shipCount(); ++i)
		if (!b.shipWrecked(i) && (side < 0 || b.shipSide(i) == side) && b.shipActivity(i) == a) ++k;
	return k;
}

// Side 1 is sent 600 km away and both fleets spread into squadrons 30 km apart, all at rest.
static void Spread(Battle& b) {
	int k[2] = {0, 0};
	for (int i = 0; i < b.shipCount(); ++i) {
		int side = b.shipSide(i);
		int n = k[side]++;
		double x = side ? 600000.0 : 0.0;
		Vec3 p{x + (n % 6) * 30000.0 + (n / 6) * 2000.0 * (n % 2 ? 1 : -1), (n / 6) * 300.0, (n % 6) * 1000.0};
		b.placeShip(i, p, b3Quat_identity, b3Vec3{0, 0, 0});
	}
}

static double MeanMs(Battle& b, double seconds) {
	double total = 0;
	int ticks = (int)(seconds / Battle::kDt);
	for (int t = 0; t < ticks; ++t) {
		b.step();
		total += b.lastStepMs();
	}
	return total / ticks;
}

int main(int argc, char** argv) {
	fs::path dir = "game/data/ships";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::string(argv[i]) == "--data") dir = argv[++i];
	std::vector<HullDef> hulls = LoadHulls(dir);

	// A fight: the fleets start 40 km apart, inside the hot range, so everyone is hot.
	{
		Battle on(Make(30, 2, true), hulls), off(Make(30, 2, false), hulls);
		Run(on, 1);
		Check(Count(on, A::Hot) == on.shipCount(), "fleets 40 km apart: every ship is hot");
		Run(on, 29);
		Run(off, 30);
		Check(on.stateHash() == off.stateHash(), "an all-hot fight is identical with activity levels on or off");
	}

	// Out of contact.
	{
		Battle b(Make(30, 2, true), hulls);
		Spread(b);
		Run(b, 2);
		std::printf("spread at rest: %d hot, %d warm, %d cold\n", Count(b, A::Hot), Count(b, A::Warm), Count(b, A::Cold));
		Check(Count(b, A::Cold) == b.shipCount(), "fleets 600 km apart and at rest: every ship is cold");

		// One ship moves: it is warm, and so is anything it passes close to.
		int mover = 0;
		Vec3 p = b.shipView(mover).position;
		b.orderMove(mover, Vec3{p.x, p.y + 20000, p.z});
		Run(b, 2);
		Check(b.shipActivity(mover) == A::Warm, "a ship moving out of contact is warm");
		Check(b.shipView(mover).position.y > p.y + 5, "and it still flies");

		// An enemy comes within the hot range of it.
		int enemy = -1;
		for (int i = 0; i < b.shipCount() && enemy < 0; ++i)
			if (b.shipSide(i) == 1) enemy = i;
		Vec3 q = b.shipView(mover).position;
		b.placeShip(enemy, Vec3{q.x + 60000, q.y, q.z}, b3Quat_identity, b3Vec3{0, 0, 0});
		Run(b, 0.5);
		Check(b.shipActivity(mover) == A::Hot && b.shipActivity(enemy) == A::Hot, "an enemy within 100 km makes both hot");
		Check(Count(b, A::Cold, 1) > 0, "the rest of the far fleet stays cold");
	}

	// Determinism with ships changing level.
	{
		uint64_t h[2];
		for (int w = 0; w < 2; ++w) {
			Battle b(Make(30, w ? 4 : 1, true), hulls);
			Spread(b);
			for (int i = 0; i < b.shipCount(); i += 7) {
				Vec3 p = b.shipView(i).position;
				b.orderMove(i, Vec3{p.x + (b.shipSide(i) ? -1 : 1) * 300000.0, p.y, p.z});
			}
			Run(b, 40);
			h[w] = b.stateHash();
		}
		Check(h[0] == h[1], "determinism: ships changing level, 1 vs 4 workers");
	}

	// What it saves: 150 ships a side spread out of contact, a few moving.
	{
		double ms[2];
		for (int k = 0; k < 2; ++k) {
			Battle b(Make(150, 4, k == 0), hulls);
			Spread(b);
			for (int i = 0; i < b.shipCount(); i += 10) {
				Vec3 p = b.shipView(i).position;
				b.orderMove(i, Vec3{p.x, p.y + 50000, p.z});
			}
			Run(b, 2);
			ms[k] = MeanMs(b, 10);
		}
		std::printf("300 ships out of contact: %.2f ms a tick with activity levels, %.2f ms without\n", ms[0], ms[1]);
		// Timing is printed, not checked: CI machines are too noisy for a pass/fail on it.
	}

	std::printf("\n%s (%d failures)\n", g_failures ? "ACTIVITY TEST FAIL" : "ACTIVITY TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
