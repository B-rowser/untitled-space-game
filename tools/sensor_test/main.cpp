// Sensor test: visual and thermal detection ranges, running cold, line-of-sight occlusion, track
// memory, and guns holding fire at what they cannot see. Exits non-zero on failure.
//
//   sensor_test [--data game/data/ships]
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

// One ship of each hull per side. Everything except a side-0 frigate (the watcher) and a side-1
// frigate (the target) is parked far away, cold, so only those two matter.
struct Scene {
	Battle b;
	int watcher = -1, target = -1;
	Scene(const std::vector<HullDef>& hulls, bool fire) : b(Settings(fire), hulls) {
		for (int i = 0; i < b.shipCount(); ++i) {
			if (b.shipHull(i) == 2 && b.shipSide(i) == 0) watcher = i;
			else if (b.shipHull(i) == 2 && b.shipSide(i) == 1) target = i;
			else {
				b.placeShip(i, Vec3{(b.shipSide(i) ? 1 : -1) * 2.0e6 + i * 5000.0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
				b.setRunCold(i, true);
			}
		}
		b.placeShip(watcher, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
	}
	static Battle::Settings Settings(bool fire) {
		Battle::Settings s;
		s.shipsPerSide = 5;
		s.debrisPieces = 0;
		s.autoFire = fire;
		s.uplink = false;
		s.cruiseDrive = false;  // every ship shares (uplink has its own test)
		return s;
	}
	void put(double z, b3Vec3 vel = {0, 0, 0}) { b.placeShip(target, Vec3{0, 0, z}, b3Quat_identity, vel); }
	void run(int ticks) {
		for (int t = 0; t < ticks; ++t) b.step();
	}
	const Track& track() const { return b.tracks(0)[target]; }
};

int main(int argc, char** argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	fs::path dir = "game/data/ships";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::string(argv[i]) == "--data") dir = argv[++i];
	std::vector<HullDef> hulls = LoadHulls(dir);
	float range = 0;  // the frigate's sensor mast: how far it sees another frigate by eye
	for (const ModuleDef& m : hulls[2].modules)
		if (m.type == ModuleType::Sensor) range = std::max(range, m.range);
	const double seenAt = 0.8 * range, lostAt = 1.25 * range;

	{
		Scene s(hulls, false);
		s.put(seenAt);
		s.run(Battle::kSenseEvery + 1);
		Check(s.track().fresh && (s.track().bands & 1), "frigate seen by eye inside sensor range");
		Check(s.b.shipDetects(s.watcher, s.target) & 1, "the watcher's own detection is reported");
		Check(std::fabs(s.b.visualReach(s.watcher, 2) - range) < 1.0 && s.b.visualReach(s.watcher, 0) < range * 0.5,
			  "visual reach: sensor range for a frigate, much less for a fighter");

		s.put(lostAt);
		s.run(Battle::kSenseEvery);
		Check(!s.track().fresh && s.track().known, "idle frigate beyond range: lost, still remembered");

		// Burning hard toward a far point: hot engines show on thermal beyond visual range.
		s.b.orderMove(s.target, Vec3{0, 0, lostAt + 20000});
		s.run(Battle::kSenseEvery * 3);
		std::printf("target heat while burning %.0f MW\n", s.b.shipHeat(s.target) / 1e6);
		Check(s.track().fresh && s.track().bands == 2, "burning frigate beyond range seen on thermal only");

		s.b.orderStop(s.target);
		s.put(lostAt);
		s.b.setRunCold(s.target, true);
		s.run(Battle::kSenseEvery * 2);
		std::printf("target heat running cold %.1f MW\n", s.b.shipHeat(s.target) / 1e6);
		Check(!s.track().fresh, "cold frigate beyond range is not seen");
		Check(s.b.shipSystems(s.target).thrust == 0 && s.b.shipSystems(s.target).gunsReady == 0, "running cold shuts engines and guns");

		s.run((int)(Battle::kTrackMemory * 30) + 30);
		Check(!s.track().known, "track dropped after its memory runs out");
	}
	{
		Scene s(hulls, false);
		s.put(6000);
		s.b.setOccluders({Occluder{Vec3{0, 0, 3000}, 400}});
		s.run(Battle::kSenseEvery + 1);
		Check(!s.track().known, "asteroid between them blocks the line of sight");
		s.b.setOccluders({});
		s.run(Battle::kSenseEvery);
		Check(s.track().fresh, "seen again once the line of sight is clear");
	}
	{
		Scene s(hulls, true);
		s.put(3000);
		s.b.setOccluders({Occluder{Vec3{0, 0, 1500}, 300}});
		s.run(90);
		long hidden = s.b.totals().roundsFired;
		s.b.setOccluders({});
		s.run(90);
		long seen = s.b.totals().roundsFired - hidden;
		std::printf("rounds fired while hidden %ld, after %ld\n", hidden, seen);
		Check(hidden == 0 && seen > 0, "guns hold fire at what the side cannot see");
	}

	// M3 bands: give every frigate a radar, a lidar, a grav sensor and a jammer.
	std::vector<HullDef> m3 = hulls;
	const float radar = 3.0f * range, lidar = 0.5f * range, gravR = 4.0f * range, jamR = 2.0f * range;
	{
		auto add = [&](ModuleType t, SensorBand band, float r, const char* name) {
			ModuleDef m{};
			m.type = t;
			m.band = band;
			m.name = name;
			m.half = b3Vec3{1, 1, 1};
			m.center = b3Vec3{0, 0, 0};
			m.mass = 1;
			m.hp = 100;
			m.range = r;
			m.priority = 2;
			m3[2].modules.push_back(m);
		};
		add(ModuleType::Sensor, SensorBand::Radar, radar, "Radar");
		add(ModuleType::Sensor, SensorBand::Lidar, lidar, "Lidar");
		add(ModuleType::Sensor, SensorBand::Grav, gravR, "Grav");
		add(ModuleType::Jammer, SensorBand::Passive, jamR, "Jammer");
		FinishHullDef(m3[2]);
	}
	{
		Scene s(m3, false);
		s.b.setRunCold(s.target, true);
		s.put(1.6 * range);  // beyond eye and heat, inside radar
		s.run(Battle::kSenseEvery + 1);
		Check(!s.track().known, "EMCON 1 (default): no radar, the cold frigate is not seen");
		s.b.setEmcon(s.watcher, 0);
		s.run(Battle::kSenseEvery);
		Check(s.track().fresh && (s.track().bands & kSenseRadar) && s.track().classKnown, "EMCON 0: radar finds it and knows its class");
		Check(s.b.shipDetects(s.target, s.watcher) & kSenseEM, "the radar is heard on EM by the ship it finds");
		Check(s.track().error < 0.01 * 1.6 * range, "a radar track is accurate");

		s.b.setRunCold(s.target, false);
		s.b.setEmcon(s.target, 0);
		s.b.setJamming(s.target, true);
		s.run(Battle::kSenseEvery);
		Check(!(s.track().bands & kSenseRadar) && (s.track().bands & kSenseEM), "a jammer hides it from radar, but is heard on EM");
		Check(!s.track().classKnown && s.track().error > 1000, "an EM-only track is rough and has no class");
		const Vec3 truth = s.b.shipView(s.target).position;
		const double off = std::sqrt((truth.x - s.track().pos.x) * (truth.x - s.track().pos.x) + (truth.y - s.track().pos.y) * (truth.y - s.track().pos.y) +
									 (truth.z - s.track().pos.z) * (truth.z - s.track().pos.z));
		Check(off <= s.track().error + 1, "the track's position is off by no more than its error");
		s.b.setJamming(s.target, false);
		s.b.setEmcon(s.target, 3);

		// Grav: a burning frigate behind an asteroid, far beyond every other band.
		s.b.setEmcon(s.watcher, 1);
		s.put(3.5 * range);
		s.b.setOccluders({Occluder{Vec3{0, 0, 1.75 * range}, 2000}});
		s.b.orderMove(s.target, Vec3{0, 0, 6.0 * range});
		s.run((int)(Battle::kGravEvery * 30) + 2 * Battle::kSenseEvery * Battle::kWarmSenseEvery);  // far off, the watcher is warm: it sweeps once a second
		Check((s.track().bands & kSenseGrav) && !(s.track().bands & ~kSenseGrav), "grav feels a burning ship through rock, far out");
		s.b.orderStop(s.target);
		s.b.setOccluders({});

		// Lidar: the gun target is painted (a laser lock) and hears it.
		s.put(0.4 * range);
		s.b.setEmcon(s.target, 1);
		s.b.orderAttack(s.watcher, s.target);
		s.run(Battle::kSenseEvery * 3);
		Check(s.b.locked(s.watcher, s.target) && s.track().error < 10, "lidar paints the attack target: locked, precise");
		Check(s.b.shipDetects(s.target, s.watcher) & kSenseEM, "the painted ship hears the lidar");
		s.b.setEmcon(s.watcher, 2);
		s.run(Battle::kSenseEvery);
		Check(!s.b.locked(s.watcher, s.target), "EMCON 2: no lidar");
	}

	{
		// Own signature: what the HUD shows about how far the enemy picks a ship up.
		Scene s(hulls, false);
		s.put(seenAt);
		s.run(Battle::kSenseEvery + 1);
		Battle::Signature warm = s.b.signature(s.target);
		Check(std::fabs(warm.visual - Battle::kRefPassive) < 1.0, "signature: a frigate is seen by eye at a frigate's sensor range");
		Check(s.b.spottedBy(s.target) & 1, "signature: the target knows it is spotted (by eye)");
		s.b.setRunCold(s.target, true);
		s.b.setEmcon(s.target, 2);
		s.run(Battle::kSenseEvery * 2);
		Battle::Signature cold = s.b.signature(s.target);
		Check(cold.thermal < 0.7 * warm.thermal && cold.em == 0 && warm.em > 0, "signature: cold and EMCON 2 cut heat and EM");
		s.b.setRunCold(s.target, false);
		s.b.setEmcon(s.target, 0);
		s.run(Battle::kSenseEvery);
		Battle::Signature loud = s.b.signature(s.target);
		std::printf("frigate signature km: eye %.0f heat %.0f/%.0f radar %.0f EM %.0f/%.0f grav %.0f\n", warm.visual / 1e3,
					warm.thermal / 1e3, cold.thermal / 1e3, warm.radar / 1e3, warm.em / 1e3, loud.em / 1e3, warm.grav / 1e3);
		Check(loud.em >= warm.em, "signature: EMCON 0 is no quieter on EM");
		s.put(lostAt * 3);
		s.b.setRunCold(s.target, true);
		s.b.setEmcon(s.target, 3);
		s.run(Battle::kSenseEvery * (Battle::kWarmSenseEvery + 2));  // out of contact: sweeps once a second
		Check(s.b.spottedBy(s.target) == 0, "signature: far off and dark, it is not spotted");
	}

	std::printf("\n%s (%d failures)\n", g_failures ? "SENSOR TEST FAIL" : "SENSOR TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
