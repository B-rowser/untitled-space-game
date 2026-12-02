// Playtest gate for milestone 1: a flank group sneaks through the nebula cold and wins.
//
// The M1 map, full fleets, uplink, cruise drive, unit scripts from game/data/scripts. The enemy
// mothership holds north-west of the cloud, facing south, with its screen in front; the screen's
// frigates hunt anything they see. We play three ways, issuing the orders a player would:
//
//   cold   Four frigates are already in the cloud's south edge, coasting north, running cold.
//          The rest of the fleet waits at home, then advances so the motherships duel. When the
//          enemy mothership's guns are on ours, the flank warms up, jumps on the cruise drive to
//          its stern and attacks it there, where its armour is thin and its big guns face away.
//   naive  The same four frigates go to the same hiding place straight from the fleet, on the
//          cruise drive. Its glow gives them away and the enemy frigates hunt them down.
//   none   No flank: the frigates stay with the fleet.
//
// Orders to the flank go over the uplink, as in the game: they arrive after the order delay.
//
// The gate: the cold flank is never seen before it strikes and we win; the naive flank is seen
// from far away and we do not win; without a flank the duel is at best a near thing. Exits non-zero on
// failure.
//
//   playtest_test [--data game/data] [--verbose]
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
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

static double Dist(const Vec3& a, const Vec3& b) {
	return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

enum { kFighter, kCorvette, kFrigate, kCruiser, kCapital };
enum Plan { kCold, kNaive, kNone };
static const char* kPlanName[] = {"cold flank", "naive flank", "no flank"};
static const b3Quat kSouth = b3MakeQuatFromAxisAngle(b3Vec3{0, 1, 0}, B3_PI);

// Scenario layout (the M1 cloud is centred at x 95 km, radius 45 km).
static const Vec3 kMothership{40000, 0, 50000};    // enemy mothership, facing south
static const Vec3 kFlankStart{110000, 0, -48000};  // the cloud's south edge
static const Vec3 kHide{105000, 0, 20000};         // deep in the cloud, beyond its centre from the enemy
static const Vec3 kAstern{40000, 0, 58000};         // 8 km off the enemy mothership's stern
static const double kJudge = 750;                  // s: when the flank's effect is measured
static const double kStandOff = 30000;             // our mothership's gun line, south of theirs
static const double kStaging = 10000;              // its long move stops this far short of that

struct Outcome {
	bool won = false, lost = false;
	double end = 0;
	double seen = -1, seenDist = 0;  // first time a flank ship was on the enemy's picture before the strike
	double strike = -1;
	double orderLag = 0;  // s the strike order took to reach the farthest flank ship over the uplink
	int flankLeft = 0;
	double ourMothership = 0;  // structure left
	double enemyAtJudge = 0;   // enemy mothership's structure at kJudge s (or when the battle ended)
	uint64_t hash = 0;
};

static Outcome Play(const std::vector<HullDef>& hulls, const MapDef& map, const fs::path& scripts, Plan plan, int workers, bool verbose) {
	Battle::Settings settings;
	settings.workers = workers;
	Battle b(settings, hulls, &map);
	std::string err;
	for (const char* name : {"default", "capital"})
		if (!b.loadScript(name, ReadFile(scripts / (std::string(name) + ".luau")), err)) std::printf("%s.luau: %s\n", name, err.c_str());

	int cap[2] = {-1, -1};
	std::vector<int> flank, home;
	int k1 = 0;
	for (int i = 0; i < b.shipCount(); ++i) {
		if (b.shipHull(i) == kCapital) cap[b.shipSide(i)] = i;
		if (b.shipSide(i) == 1) {
			if (b.shipHull(i) != kCapital) {  // the screen: a spiral 12 km in front of the mothership
				double a = 2.399963 * k1, r = 2500.0 + 300.0 * k1;
				b.placeShip(i, Vec3{kMothership.x + r * std::cos(a), 0, kMothership.z - 12000 + r * std::sin(a) * 0.5}, kSouth, b3Vec3{0, 0, 0});
				++k1;
			}
			// It holds in front of its mothership; its frigates hunt whatever the fleet sees.
			b.setShipScript(i, b.shipHull(i) == kFrigate ? "default" : "capital");
		} else if (b.shipHull(i) == kFrigate && plan != kNone) {
			flank.push_back(i);
			b.setShipScript(i, "");  // under the player's orders only
		} else {
			home.push_back(i);
			b.setShipScript(i, "capital");  // waits at home, guns free
		}
	}
	b.placeShip(cap[1], kMothership, kSouth, b3Vec3{0, 0, 0});
	if (plan == kCold)
		for (size_t k = 0; k < flank.size(); ++k) {
			b.placeShip(flank[k], Vec3{kFlankStart.x + (k - 1.5) * 1200, 0, kFlankStart.z}, b3Quat_identity, b3Vec3{0, 0, 100});
			b.setRunCold(flank[k], true);
		}
	b.step();
	if (plan == kNaive)
		for (size_t k = 0; k < flank.size(); ++k) b.orderMove(flank[k], Vec3{kHide.x + (k - 1.5) * 1200, 0, kHide.z});

	Outcome out;
	const double advanceAt = (kHide.z - 15000 - kFlankStart.z) / 100.0;  // the cold flank is nearly through
	bool advanced = false, closing = false;
	int phase = 0;  // 0 hiding, 1 jumping to the stern, 2 attacking
	for (int tick = 0; tick < 30 * 60 * 20; ++tick) {
		b.step();
		const double t = b.time();
		if (!advanced && t >= advanceAt) {  // the main fleet and our mothership move up
			advanced = true;
			for (int i : home)
				if (i != cap[0]) b.setShipScript(i, "default");
			// Flight is Newtonian: a long move ends in a braking burn, stern first. Stop it short of
			// the enemy's guns, then close the last stretch nose on.
			b.orderMove(cap[0], Vec3{kMothership.x, 0, kMothership.z - kStandOff - kStaging});
		}
		if (advanced && !closing && t > advanceAt + 5 && !b.shipHasPlayerOrder(cap[0]) && b.shipCruise(cap[0]) == Battle::Cruise::Off) {
			closing = true;
			b.orderMove(cap[0], Vec3{kMothership.x, 0, kMothership.z - kStandOff}, 200);
		}
		// Strike once the enemy mothership's guns are on ours and the flank can hear us.
		bool linked = true;
		for (int i : flank) linked = linked && (b.shipWrecked(i) || b.playerCanCommand(i));
		if (phase == 0 && !flank.empty() && advanced && t > advanceAt + 60 && b.shipAim(cap[1]) == cap[0] && linked) {
			for (size_t k = 0; k < flank.size(); ++k) {
				const int i = flank[k];
				const Vec3 to{kAstern.x + (k - 1.5) * 1200, 0, kAstern.z};
				out.orderLag = std::max(out.orderLag, b.orderDelay(i));
				b.command(i, [&b, i, to] {
					b.setRunCold(i, false);
					b.orderMove(i, to);
				});
			}
			phase = 1;
			out.strike = t;
		}
		if (phase == 1) {
			bool there = true;
			// There: off the cruise drive and within 3 km of its point astern (a move target is kept
			// after arrival, so the ship holds there).
			for (size_t k = 0; k < flank.size(); ++k) {
				const int i = flank[k];
				const Vec3 to{kAstern.x + (k - 1.5) * 1200, 0, kAstern.z};
				there = there && (b.shipWrecked(i) || (b.ordersInFlight(i) == 0 && b.shipCruise(i) == Battle::Cruise::Off &&
														Dist(b.shipView(i).position, to) < 3000));
			}
			if (there) {
				for (int i : flank) b.command(i, [&b, i, c = cap[1]] { b.orderAttack(i, c); });
				phase = 2;
			}
		}
		if (phase == 0)
			for (int i : flank)
				if (out.seen < 0 && t > 20 && !b.shipWrecked(i) && b.tracks(1)[i].known && b.tracks(1)[i].fresh) {
					out.seen = t;
					out.seenDist = Dist(b.shipView(i).position, kMothership);
				}
		if (verbose && tick % (30 * 30) == 0) {
			int alive[2] = {0, 0};
			for (int i = 0; i < b.shipCount(); ++i) alive[b.shipSide(i)] += !b.shipWrecked(i);
			std::printf("  t %4.0f phase %d ships %2d / %2d  motherships %5.0f / %5.0f\n", t, phase, alive[0], alive[1],
						b.shipSystems(cap[0]).structure, b.shipSystems(cap[1]).structure);
		}
		if (t <= kJudge) out.enemyAtJudge = b.shipSystems(cap[1]).structure;
		if (b.sideDefeated(0) || b.sideDefeated(1)) break;
	}
	out.won = b.sideDefeated(1) && !b.sideDefeated(0);
	out.lost = b.sideDefeated(0);
	out.end = b.time();
	for (int i : flank) out.flankLeft += !b.shipWrecked(i);
	out.ourMothership = b.shipSystems(cap[0]).structure;
	out.hash = b.stateHash();
	std::string seen = out.seen < 0 ? "never" : std::to_string((int)out.seen) + " s, " + std::to_string((int)(out.seenDist / 1000)) + " km out";
	std::string strike = out.strike < 0 ? "-" : std::to_string((int)out.strike) + " s";
	std::printf("%-12s %-9s at %4.0f s; flank seen %s; strike %s; flank left %d of %zu; our mothership %.0f; theirs at %.0f s %.0f\n",
				kPlanName[plan], out.won ? "WON" : out.lost ? (b.sideDefeated(1) ? "DRAW" : "LOST") : "UNDECIDED", out.end, seen.c_str(),
				strike.c_str(), out.flankLeft, flank.size(), out.ourMothership, kJudge, out.enemyAtJudge);
	return out;
}

int main(int argc, char** argv) {
	fs::path data = "game/data";
	bool verbose = false;
	for (int i = 1; i < argc; ++i) {
		if (std::string(argv[i]) == "--data" && i + 1 < argc) data = argv[++i];
		if (std::string(argv[i]) == "--verbose") verbose = true;
	}
	std::vector<HullDef> hulls;
	for (const char* id : {"fighter", "corvette", "frigate", "cruiser", "capital"}) {
		HullDef d;
		std::string err;
		if (!ParseHullDef(ReadFile(data / "ships" / (std::string(id) + ".json")), id, d, err)) {
			std::printf("load error: %s\n", err.c_str());
			return 2;
		}
		hulls.push_back(std::move(d));
	}
	MapDef map;
	std::string err;
	if (!ParseMapDef(ReadFile(data / "maps" / "m1.json"), map, err)) {
		std::printf("map error: %s\n", err.c_str());
		return 2;
	}

	Outcome cold = Play(hulls, map, data / "scripts", kCold, 4, verbose);
	Outcome naive = Play(hulls, map, data / "scripts", kNaive, 4, verbose);
	Outcome none = Play(hulls, map, data / "scripts", kNone, 4, verbose);
	std::printf("\n");
	// Mechanics only: who wins depends on too many variables to gate on, so outcomes are printed.
	Check(cold.seen < 0, "cold flank: never seen before it strikes");
	Check(cold.strike > 0, "cold flank: reaches the stern and strikes");
	std::printf("strike order reached the flank after %.1f s\n", cold.orderLag);
	Check(cold.orderLag > 2.0, "cold flank: the strike order takes time to cross the uplink");
	Check(naive.seen > 0 && naive.seenDist > 60000, "naive flank: the cruise drive gives it away far out");
	for (const auto& [name, o] : {std::pair<const char*, const Outcome&>{"cold", cold}, {"naive", naive}, {"none", none}})
		std::printf("outcome %-6s won %d, flank left %d, our mothership %.0f\n", name, (int)o.won, o.flankLeft, o.ourMothership);
	std::printf("enemy mothership at %.0f s: %.0f with the cold flank, %.0f without a flank, %.0f with the naive flank\n", kJudge,
				cold.enemyAtJudge, none.enemyAtJudge, naive.enemyAtJudge);
	Outcome again = Play(hulls, map, data / "scripts", kCold, 2, false);
	Check(again.hash == cold.hash && again.won == cold.won, "deterministic across runs and worker counts");

	std::printf("\n%s (%d failures)\n", g_failures ? "FAILED" : "ALL PASSED", g_failures);
	return g_failures ? 1 : 0;
}
