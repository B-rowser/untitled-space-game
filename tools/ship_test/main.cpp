// Ship model test: loads the design files, prints what each hull derives to, and checks hit
// resolution, failure effects, the autopilot and determinism. Exits non-zero on any failure.
//
//   ship_test [--data game/data/ships]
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
	const char* order[] = {"fighter", "corvette", "frigate", "cruiser", "capital"};
	for (const char* id : order) {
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

static int FindModule(const HullDef& d, const char* name) {
	for (size_t i = 0; i < d.modules.size(); ++i)
		if (d.modules[i].name == name) return (int)i;
	return -1;
}

int main(int argc, char** argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	std::string dir = "game/data/ships";
	for (int i = 1; i < argc; ++i)
		if (std::string(argv[i]) == "--data" && i + 1 < argc) dir = argv[++i];
	std::vector<HullDef> hulls = LoadHulls(dir);

	std::printf("%-9s %-9s %7s %5s %10s %8s %8s %9s %7s %7s\n", "hull", "name", "length", "mods", "mass t", "accel", "turn", "power MW", "draw", "cruise");
	for (const HullDef& d : hulls)
		std::printf("%-9s %-9s %7.0f %5zu %10.0f %8.2f %8.3f %9.1f %7.1f %7.0f\n", d.id.c_str(), d.name.c_str(), d.length, d.modules.size(),
					d.mass / 1000, d.accel, d.turnAccel, d.powerOutput / 1e6, d.powerDraw / 1e6, d.cruiseSpeed);
	std::printf("\n");

	// --- hit resolution on a frigate ----------------------------------------------------------
	const HullDef& fr = hulls[2];
	ShipSystems sys;
	sys.Reset(fr);
	int frGuns = 0;
	for (const ModuleDef& m : fr.modules) frGuns += m.type == ModuleType::Gun;
	Check(sys.thrust > 0 && sys.torque > 0 && sys.sensorRange > 0 && sys.gunsReady == frGuns, "frigate starts fully working");

	int engP = FindModule(fr, "Engine P"), engS = FindModule(fr, "Engine S"), reactor = FindModule(fr, "Reactor");
	b3Vec3 behind = {fr.modules[engP].center.x, fr.modules[engP].center.y, -200.0f};
	HitReport h = ResolveHit(fr, sys, behind, b3Vec3{0, 0, 1}, Shot{300, 120});
	Check(h.penetrated && h.face == kStern && !h.modules.empty() && h.modules[0] == engP, "shot from astern hits the port engine first");
	Check(sys.state[engP] == ModuleState::Degraded && sys.thrust < fr.accel * fr.mass * 0.99f, "degraded engine lowers thrust");

	ShipSystems bounce;
	bounce.Reset(fr);
	h = ResolveHit(fr, bounce, b3Vec3{0, 0, 500}, b3Vec3{0, 0, -1}, Shot{300, 30});
	Check(h.hitHull && !h.penetrated && h.face == kBow && h.modules.empty(), "weak shot bounces off bow armour");

	for (int i = 0; i < 4; ++i) {
		ResolveHit(fr, sys, behind, b3Vec3{0, 0, 1}, Shot{300, 120});
		ResolveHit(fr, sys, b3Vec3{-behind.x, behind.y, behind.z}, b3Vec3{0, 0, 1}, Shot{300, 120});
	}
	Check(sys.state[engP] == ModuleState::Destroyed && sys.state[engS] == ModuleState::Destroyed && sys.thrust == 0,
		  "both engines destroyed: no main thrust");
	Check(sys.torque > 0, "thrusters still turn the ship");

	ShipSystems deep;
	deep.Reset(fr);
	b3Vec3 above = {fr.modules[reactor].center.x, 300.0f, fr.modules[reactor].center.z};
	for (int i = 0; i < 20 && deep.hp[reactor] > 0; ++i) ResolveHit(fr, deep, above, b3Vec3{0, -1, 0}, Shot{400, 200});
	Check(deep.hp[reactor] <= 0 && deep.powerOutput == 0 && deep.thrust == 0 && deep.torque == 0 && deep.sensorRange == 0,
		  "reactor destroyed: blackout");

	// Internal shielding: the same shot reaches less deep into a capital ship.
	const HullDef& cap = hulls[4];
	ShipSystems capSys;
	capSys.Reset(cap);
	h = ResolveHit(cap, capSys, b3Vec3{0, 2000, cap.modules[0].center.z}, b3Vec3{0, -1, 0}, Shot{5000, 290});
	Check(h.penetrated && h.modules.empty(), "capital core reactor shielded by depth from a light hit");

	// Power rationing: a cruiser that loses a reactor keeps engines and starves guns first.
	const HullDef& cr = hulls[3];
	ShipSystems crSys;
	crSys.Reset(cr);
	int rP = FindModule(cr, "Reactor P");
	crSys.hp[rP] = 0;
	crSys.Update(cr);
	int lastGun = -1;
	for (size_t i = 0; i < cr.modules.size(); ++i)
		if (cr.modules[i].type == ModuleType::Gun) lastGun = (int)i;
	Check(crSys.thrust > 0.99f * cr.accel * cr.mass && crSys.powerFraction[lastGun] < 1.0f,
		  "cruiser on one reactor: engines fed, guns rationed");

	// --- flying ------------------------------------------------------------------------------
	Battle::Settings bs;
	bs.workers = 4;
	bs.shipsPerSide = 20;  // 2 frigates per side
	bs.debrisPieces = 2000;
	bs.autoFire = false;  // this test is about flying; battle_test covers combat
	auto run = [&](int workers, bool print) {
		Battle::Settings s = bs;
		s.workers = workers;
		Battle b(s, hulls);
		int frig = -1, frig2 = -1;
		for (int i = 0; i < b.shipCount(); ++i)
			if (b.shipSide(i) == 0 && b.shipHull(i) == 2) (frig < 0 ? frig : frig2) = i;
		ShipView v0 = b.shipView(frig);
		Vec3 target = {v0.position.x + 600, v0.position.y, v0.position.z + 2500};
		b.orderMove(frig, target);
		// Knock out the second frigate's engines from astern, then order it to move too.
		ShipView w0 = b.shipView(frig2);
		for (int k = 0; k < 6; ++k)
			for (float x : {fr.modules[engP].center.x, -fr.modules[engP].center.x}) {
				Vec3 o = {w0.position.x + x, w0.position.y, w0.position.z - 400};
				b.fire(o, b3Vec3{0, 0, 1}, Shot{300, 120});
			}
		b.orderMove(frig2, Vec3{target.x - 1500, target.y, target.z});  // not onto the first one
		ShipView w1{};
		for (int t = 0; t < 30 * 90; ++t) {
			b.step();
			if (t == 30 * 20) w1 = b.shipView(frig2);  // after 20 s
		}
		ShipView v1 = b.shipView(frig);
		double dx = v1.position.x - target.x, dy = v1.position.y - target.y, dz = v1.position.z - target.z;
		double miss = std::sqrt(dx * dx + dy * dy + dz * dz);
		double moved2 = std::hypot(w1.position.x - w0.position.x, w1.position.z - w0.position.z);
		if (print) {
			std::printf("frigate arrival miss %.1f m, speed %.2f m/s; engineless frigate moved %.0f m in 20 s\n", miss, b3Length(v1.velocity), moved2);
			Check(miss < 60 && b3Length(v1.velocity) < 2.0f, "frigate flies 2.6 km and stops at the target");
			Check(b.shipSystems(frig2).thrust == 0 && moved2 < 0.5 * std::hypot(600.0, 2500.0), "engineless frigate crawls on thrusters only");
		}
		return b.stateHash();
	};
	uint64_t a = run(4, true), b = run(4, false), c = run(1, false);
	std::printf("hashes %016llx %016llx %016llx\n", (unsigned long long)a, (unsigned long long)b, (unsigned long long)c);
	Check(a == b && a == c, "determinism with hits and orders (repeat, 1 vs 4 workers)");

	std::printf("\n%s (%d failures)\n", g_failures ? "SHIP TEST FAIL" : "SHIP TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
