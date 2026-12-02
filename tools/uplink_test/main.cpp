// Uplink test: the relay chain, fighters joining through uplink ships, sensor sharing, cut-off
// ships, player orders, mothership takeover and defeat. Exits non-zero on failure.
//
//   uplink_test [--data game/data/ships]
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
			put(i, (b.shipSide(i) ? 1 : -1) * 5.0e6 + i * 5000.0, 0);
		}
	}
	static Battle::Settings Settings() {
		Battle::Settings s;
		s.shipsPerSide = 5;
		s.debrisPieces = 0;
		s.autoFire = false;
		s.avoidance = false;
		return s;
	}
	void put(int i, double x, double y) { b.placeShip(i, Vec3{x, y, 0}, b3Quat_identity, b3Vec3{0, 0, 0}); }
	void sense() {
		for (int t = 0; t < Battle::kSenseEvery; ++t) b.step();
	}
	void kill(int i) {
		for (int k = 0; k < 400 && !b.shipWrecked(i); ++k) {
			ShipView v = b.shipView(i);
			Vec3 from{v.position.x + 5000.0, v.position.y + 37.0 * (k % 7), v.position.z + 23.0 * (k % 5)};
			b3Vec3 dir = b3Normalize(b3Vec3{(float)(v.position.x - from.x), (float)(v.position.y - from.y), (float)(v.position.z - from.z)});
			b.fire(from, dir, Shot{1e6f, 1e5f});
		}
	}
};

int main(int argc, char** argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	fs::path dir = "game/data/ships";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::string(argv[i]) == "--data") dir = argv[++i];
	std::vector<HullDef> hulls = LoadHulls(dir);
	auto uplinkRange = [&](int h) {
		for (const ModuleDef& m : hulls[h].modules)
			if (m.type == ModuleType::Uplink) return m.range;
		return 0.0f;
	};
	const float rCap = uplinkRange(kCapital), rFrig = uplinkRange(kFrigate), rCorv = uplinkRange(kCorvette);
	std::printf("uplink ranges: capital %.0f, frigate %.0f, corvette %.0f m\n", rCap, rFrig, rCorv);

	{
		Scene s(hulls);
		int cap = s.ship[0][kCapital], frig = s.ship[0][kFrigate], corv = s.ship[0][kCorvette], fig = s.ship[0][kFighter];
		int cru = s.ship[0][kCruiser], enemy = s.ship[1][kFrigate];
		// Capital at 0, frigate in its range, corvette only reachable through the frigate, fighter
		// next to the corvette, cruiser far away. An enemy frigate near the corvette only.
		const double xf = rFrig * 0.8, xc = xf + rCorv * 0.9;
		s.put(cap, 0, 0);
		s.put(frig, xf, 0);
		s.put(corv, xc, 0);
		s.put(fig, xc + rCorv * 0.8, 1000);
		s.put(cru, -2.0 * rCap, 0);
		s.put(enemy, xc + 6000, 0);
		s.sense();
		Check(s.b.mothership(0) == cap, "the capital ship is the mothership");
		Check(s.b.shipLinked(frig) && s.b.uplinkParent(frig) == cap, "frigate in range links to the mothership");
		Check(s.b.shipLinked(corv) && s.b.uplinkParent(corv) == frig, "corvette out of the capital's range relays through the frigate");
		Check(s.b.shipLinked(fig) && s.b.uplinkParent(fig) >= 0, "fighter joins through an uplink ship in range");
		Check(!s.b.shipLinked(cru) && !s.b.playerCanCommand(cru), "a ship out of every range is cut off and takes no orders");
		Check(s.b.tracks(0)[enemy].fresh, "the side sees what the corvette sees");
		Check(s.b.knowledge(cap)[enemy].fresh, "the mothership can target with the corvette's sensors");
		Check(!s.b.knowledge(cru)[enemy].known, "the cut-off cruiser does not");
		Check(s.b.linkableAt(cru, Vec3{xf + rFrig * 0.5, 0, 0}) && !s.b.linkableAt(cru, Vec3{-2.0 * rCap, 0, 0}),
			  "move hint: a spot near the chain links, the far one does not");
		Check(s.b.linkableAt(fig, Vec3{xc + rCorv * 0.5, 0, 0}) && !s.b.linkableAt(fig, Vec3{0, 0, 3.0 * rCap}),
			  "move hint: a fighter links near a relay, not far from all");

		// Cut the corvette off: it keeps seeing with its own sensors, the fleet loses the contact.
		s.put(corv, xc + rCorv * 2, 0);
		s.put(fig, 3.0 * rCap, rCap);
		s.put(enemy, xc + rCorv * 2 + 6000, 0);
		s.sense();
		Check(!s.b.shipLinked(corv) && !s.b.playerCanCommand(corv), "corvette moved out of relay range is cut off");
		Check(!s.b.shipLinked(fig), "a fighter with no uplink ship in range is cut off");
		Check(s.b.knowledge(corv)[enemy].fresh, "cut off, it still sees with its own sensors");
		Check(!s.b.tracks(0)[enemy].fresh, "the fleet no longer gets its picture");
		s.put(corv, xc, 0);
		s.sense();
		Check(s.b.shipLinked(corv), "back in range, the link comes back");
		// Emission control: EMCON 2 listens but relays and shares nothing; EMCON 3 is off the web.
		s.b.setEmcon(frig, 2);
		s.sense();
		Check(s.b.shipLinked(frig) && !s.b.shipLinked(corv), "EMCON 2: still hears orders, relays nothing");
		s.b.setEmcon(frig, 3);
		s.sense();
		Check(!s.b.shipLinked(frig) && !s.b.playerCanCommand(frig), "EMCON 3: silent, off the uplink");
		s.b.setEmcon(frig, 1);
		s.sense();
		Check(s.b.shipLinked(corv), "EMCON 1 again: the chain is back");
	}
	{
		// Proximity groups and order travel time.
		Scene s(hulls);
		int cap = s.ship[0][kCapital], frig = s.ship[0][kFrigate], corv = s.ship[0][kCorvette], fig = s.ship[0][kFighter];
		int cru = s.ship[0][kCruiser], enemy = s.ship[1][kFrigate];
		const double xf = rFrig * 0.8, xc = xf + rCorv * 0.9, far = -2.0 * rCap;
		s.put(cap, 0, 0);
		s.put(frig, xf, 0);
		s.put(corv, xc, 0);
		s.put(cru, far, 0);
		s.put(fig, far + 1000, 0);
		s.put(enemy, far - 6000, 0);
		s.sense();
		Check(s.b.shipGroup(fig) == s.b.shipGroup(cru) && s.b.shipGroup(cru) != s.b.shipGroup(cap) && s.b.shipGroup(corv) == s.b.shipGroup(cap),
			  "ships form groups by proximity; a fighter joins the big ship near it");
		Check(!s.b.shipLinked(cru) && s.b.knowledge(fig)[enemy].fresh && !s.b.tracks(0)[enemy].fresh,
			  "a cut-off group pools its sensors; the fleet does not get them");

		const double lag = s.b.orderDelay(corv);
		std::printf("order delay: frigate %.1f s, corvette %.1f s\n", s.b.orderDelay(frig), lag);
		Check(s.b.orderDelay(cap) == 0 && s.b.orderDelay(frig) > 0 && lag > s.b.orderDelay(frig) + 1,
			  "orders take longer to reach ships farther along the web");
		const Vec3 goal{xc, 0, 5000};
		s.b.command(corv, [&s, corv, goal] { s.b.orderMove(corv, goal); });
		int ticks = 0;
		while (s.b.ordersInFlight(corv) && ticks < 30 * 120) s.b.step(), ++ticks;
		Check(std::fabs(ticks / 30.0 - lag) < 0.3 && s.b.shipHasTarget(corv), "a move order arrives after its delay");
		s.b.orderStop(corv);
		s.b.command(corv, [&s, corv, goal] { s.b.orderMove(corv, goal); });
		s.put(corv, xc + rCorv * 3, 0);
		for (int t = 0; t < 30 * 60 && s.b.ordersInFlight(corv); ++t) s.b.step();
		Check(!s.b.shipHasTarget(corv), "an order reaching a ship that has been cut off is lost");
		s.b.command(cru, [&s, cru] { s.b.orderStop(cru); });
		Check(s.b.ordersInFlight(cru) == 0, "a cut-off group takes no orders");

		// A subspace relay near the cut-off cruiser: holding it puts the cruiser's area beside the
		// mothership, with no order delay; an enemy at the relay contests it.
		s.b.setRelays({RelayDef{Vec3{far + 2000, 0, 0}, 100000, 5000}});
		s.sense();
		Check(s.b.relayHolder(0) == cru && s.b.shipLinked(cru) && s.b.orderDelay(cru) == 0 && s.b.shipLinked(fig),
			  "a held relay links its area with no delay");
		s.put(enemy, far + 3000, 0);
		s.sense();
		Check(s.b.relayHolder(0) < 0 && !s.b.shipLinked(cru), "an enemy at the relay contests it: the area drops off");
		s.put(enemy, far - 6000, 0);
		s.sense();
		Check(s.b.relayHolder(0) == cru && s.b.relaySide(0) == 0, "retaken once the enemy leaves");
		s.b.setRelays({});
	}
	{
		// Redundancy: make the cruiser's uplink a command uplink too.
		std::vector<HullDef> h = hulls;
		for (ModuleDef& m : h[kCruiser].modules)
			if (m.type == ModuleType::Uplink) m.command = true;
		Scene s(h);
		int cap = s.ship[0][kCapital], cru = s.ship[0][kCruiser], frig = s.ship[0][kFrigate];
		s.put(cap, 0, 0);
		s.put(cru, 20000, 0);
		s.put(frig, 30000, 0);
		s.sense();
		Check(s.b.mothership(0) == cap && s.b.shipLinked(frig), "chain up with the capital in command");
		s.kill(cap);
		s.sense();
		Check(s.b.shipWrecked(cap) && s.b.mothership(0) == cru, "capital lost: the cruiser takes command");
		Check(s.b.takeoverPending(0) && !s.b.shipLinked(frig), "nothing is linked while it takes over");
		for (int t = 0; t < (int)(Battle::kTakeover * 30) + Battle::kSenseEvery; ++t) s.b.step();
		Check(!s.b.takeoverPending(0) && s.b.shipLinked(frig) && s.b.uplinkParent(frig) == cru, "after the takeover the chain rebuilds");
		Check(!s.b.sideDefeated(0), "the side fights on");
		s.kill(cru);
		s.sense();
		Check(s.b.sideDefeated(0) && s.b.mothership(0) == -1, "no command ship left: the side is defeated");
		Check(!s.b.sideDefeated(1), "the other side is not");
	}

	std::printf("\n%s (%d failures)\n", g_failures ? "UPLINK TEST FAIL" : "UPLINK TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
