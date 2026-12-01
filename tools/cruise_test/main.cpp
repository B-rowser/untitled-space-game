// Cruise drive test: long moves spool and cruise, short ones do not, a cruising ship cannot be
// hit and glows on thermal far away, stop orders drop it out, and it stays deterministic.
// Exits non-zero on failure.
//
//   cruise_test [--data game/data/ships]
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

struct Scene {
	Battle b;
	int ship[2][5];
	explicit Scene(const std::vector<HullDef>& hulls) : b(Settings(), hulls) {
		for (int i = 0; i < b.shipCount(); ++i) {
			ship[b.shipSide(i)][b.shipHull(i)] = i;
			b.placeShip(i, Vec3{(b.shipSide(i) ? 1 : -1) * 8.0e5, 0, i * 20000.0}, b3Quat_identity, b3Vec3{0, 0, 0});
		}
	}
	static Battle::Settings Settings() {
		Battle::Settings s;
		s.shipsPerSide = 5;
		s.debrisPieces = 0;
		s.autoFire = false;
		s.uplink = false;
		return s;
	}
	double dist(int i, const Vec3& p) {
		ShipView v = b.shipView(i);
		return std::sqrt((v.position.x - p.x) * (v.position.x - p.x) + (v.position.y - p.y) * (v.position.y - p.y) +
						 (v.position.z - p.z) * (v.position.z - p.z));
	}
};

int main(int argc, char** argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	fs::path dir = "game/data/ships";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::string(argv[i]) == "--data") dir = argv[++i];
	std::vector<HullDef> hulls = LoadHulls(dir);
	using C = Battle::Cruise;

	{
		Scene s(hulls);
		int f = s.ship[0][kFrigate];
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		const Vec3 goal{0, 0, 300000};
		s.b.orderMove(f, goal);
		s.b.step();
		Check(s.b.shipCruise(f) == C::Spooling, "a 300 km move order spools the cruise drive");
		double spoolHeat = s.b.shipHeat(f);
		int t = 1;
		for (; t < 30 * 20 && s.b.shipCruise(f) != C::Cruising; ++t) s.b.step();
		std::printf("cruising after %.1f s\n", t / 30.0);
		Check(s.b.shipCruise(f) == C::Cruising && std::fabs(t / 30.0 - Battle::kCruiseSpool) < 0.5, "drive engages after the spool time");

		// A test shot straight through it does nothing while it cruises.
		ShipView v = s.b.shipView(f);
		FireResult r = s.b.fire(Vec3{v.position.x - 3000, v.position.y, v.position.z}, b3Vec3{1, 0, 0}, Shot{1e5f, 1e4f});
		Check(r.ship != f, "a cruising ship cannot be hit");

		// The enemy capital, 500 km away, sees the drive's glow on thermal.
		int cap = s.ship[1][kCapital];
		s.b.placeShip(cap, Vec3{500000, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		for (int k = 0; k < Battle::kSenseEvery; ++k, ++t) s.b.step();
		std::printf("heat spooling %.0f GW, cruising %.0f GW, speed %.0f m/s\n", spoolHeat / 1e9, s.b.shipHeat(f) / 1e9,
					s.b.shipCruiseSpeed(f));
		Check(s.b.tracks(1)[f].fresh && s.b.tracks(1)[f].bands == 2, "its drive is seen on thermal from 500 km");

		double best = 1e18;
		for (; t < 30 * 120 && s.b.shipCruise(f) != C::Off; ++t) s.b.step();
		ShipView end = s.b.shipView(f);
		best = s.dist(f, goal);
		std::printf("dropped out after %.1f s, %.0f m from the goal at %.0f m/s\n", t / 30.0, best, b3Length(end.velocity));
		Check(s.b.shipCruise(f) == C::Off && t / 30.0 < 70, "300 km crossed in about a minute");
		Check(best < 3000 && b3Length(end.velocity) <= hulls[kFrigate].cruiseSpeed + 1, "drops out near the goal at its normal speed");
		for (int k = 0; k < 30 * 60; ++k) s.b.step();
		Check(s.dist(f, goal) < 100, "then flies the last stretch and stops");
	}
	{
		Scene s(hulls);
		int f = s.ship[0][kCorvette];
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.orderMove(f, Vec3{0, 0, 20000});
		s.b.step();
		Check(s.b.shipCruise(f) == C::Off, "a 20 km move does not use the drive");
		s.b.orderMove(f, Vec3{0, 0, 400000});
		for (int k = 0; k < 30 * 12; ++k) s.b.step();
		Check(s.b.shipCruise(f) == C::Cruising, "a long move does");
		s.b.orderStop(f);
		s.b.step();
		ShipView v = s.b.shipView(f);
		Check(s.b.shipCruise(f) == C::Off && b3Length(v.velocity) <= hulls[kCorvette].cruiseSpeed + 1, "a stop order drops it out at once");
		s.b.setRunCold(f, true);
		s.b.orderMove(f, Vec3{0, 0, 400000});
		s.b.step();
		Check(s.b.shipCruise(f) == C::Off, "running cold, the drive will not spool");
	}
	{
		auto run = [&](int workers) {
			Battle::Settings st;
			st.shipsPerSide = 20;
			st.debrisPieces = 2000;
			st.workers = workers;
			Battle b(st, hulls);
			for (int i = 0; i < b.shipCount(); ++i)
				b.orderMove(i, Vec3{(b.shipSide(i) ? 1 : -1) * 150000.0, 0, 0});
			for (int t = 0; t < 30 * 40; ++t) b.step();
			return b.stateHash();
		};
		uint64_t h1 = run(1), h2 = run(1), h4 = run(4);
		std::printf("hashes %016llx %016llx %016llx\n", (unsigned long long)h1, (unsigned long long)h2, (unsigned long long)h4);
		Check(h1 == h2 && h1 == h4, "determinism: fleets cruising IDENTICAL across repeats and workers");
	}

	std::printf("\n%s (%d failures)\n", g_failures ? "CRUISE TEST FAIL" : "CRUISE TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
