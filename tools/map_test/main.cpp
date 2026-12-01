// Map test: loading a map, planning around asteroids, flying a planned course (also under the
// cruise drive) without hitting rocks, hitting a rock, nebulae hiding ships, determinism.
// Exits non-zero on failure.
//
//   map_test [--data game/data]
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

enum { kFighter, kCorvette, kFrigate, kCruiser, kCapital };

static double Dist(const Vec3& a, const Vec3& b) {
	return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

struct Scene {
	Battle b;
	int ship[2][5];
	Scene(const std::vector<HullDef>& hulls, const MapDef& map, bool cruise, bool avoidance = true)
		: b(Settings(cruise, avoidance), hulls, &map) {
		for (int i = 0; i < b.shipCount(); ++i) {
			ship[b.shipSide(i)][b.shipHull(i)] = i;
			b.placeShip(i, Vec3{(b.shipSide(i) ? 1 : -1) * 6.0e5, 3.0e5, i * 20000.0}, b3Quat_identity, b3Vec3{0, 0, 0});
			b.setRunCold(i, true);
		}
	}
	static Battle::Settings Settings(bool cruise, bool avoidance) {
		Battle::Settings s;
		s.shipsPerSide = 5;
		s.autoFire = false;
		s.uplink = false;
		s.cruiseDrive = cruise;
		s.avoidance = avoidance;
		return s;
	}
	void put(int i, Vec3 p, b3Vec3 v = {0, 0, 0}) {
		b.setRunCold(i, false);
		b.placeShip(i, p, b3Quat_identity, v);
	}
};

int main(int argc, char** argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	fs::path data = "game/data";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::string(argv[i]) == "--data") data = argv[++i];
	std::vector<HullDef> hulls = LoadHulls(data / "ships");
	MapDef map;
	std::string err;
	Check(ParseMapDef(ReadFile(data / "maps" / "m1.json"), map, err), "m1 map loads");
	std::printf("map '%s': %zu asteroids, %zu nebulae, %zu debris fields\n", map.name.c_str(), map.asteroids.size(),
				map.nebulae.size(), map.debris.size());
	if (!err.empty()) std::printf("error: %s\n", err.c_str());

	{
		Navigator nav;
		nav.setObstacles(map.asteroids);
		const Vec3& c = map.asteroids[0].center;  // straight through the first rock
		const Vec3 a{c.x, c.y, c.z - 80000}, b{c.x, c.y, c.z + 80000};
		const double clearance = 500;
		bool blocked = !nav.clear(a, b, clearance);
		auto path = nav.plan(a, b, clearance);
		bool ok = !path.empty() && Dist(path.back(), b) < 1.0;
		Vec3 at = a;
		double len = 0;
		for (const Vec3& w : path) {
			ok = ok && nav.clear(at, w, clearance * 0.99);
			len += Dist(at, w);
			at = w;
		}
		std::printf("straight line blocked %d; path %zu waypoints, %.1f km (straight %.1f km)\n", (int)blocked, path.size(),
					len / 1000, Dist(a, b) / 1000);
		Check(blocked && ok, "planner finds a clear path through the cluster");
		Check(len < Dist(a, b) * 1.3, "and it is not much longer than the straight line");
	}
	for (int cruise = 0; cruise < 2; ++cruise) {
		Scene s(hulls, map, cruise == 1);
		int f = s.ship[0][kFrigate];
		const Vec3& c = map.asteroids[0].center;  // a course straight through the first rock
		const Vec3 a{c.x, c.y, c.z - 60000}, goal{c.x, c.y, c.z + 60000};
		s.put(f, a);
		s.b.orderMove(f, goal);
		size_t legs = s.b.shipPath(f).size();
		int t = 0;
		const int limit = cruise ? 30 * 240 : 30 * 1800;
		for (; t < limit; ++t) {
			s.b.step();
			if (Dist(s.b.shipView(f).position, goal) < 400 && b3Length(s.b.shipView(f).velocity) < 5) break;
		}
		std::printf("%s: %zu legs, %.0f s, %ld impacts, %.0f m from goal\n", cruise ? "cruise drive" : "normal drive", legs, t / 30.0,
					s.b.totals().impacts, Dist(s.b.shipView(f).position, goal));
		Check(legs > 1 && s.b.totals().impacts == 0 && t < limit, cruise ? "cruising frigate threads the cluster and arrives" : "frigate flies its course through the cluster and arrives");
	}
	{
		// Straight at a rock at 60 m/s with nothing steering: it hits and is damaged.
		Scene s(hulls, map, false, false);
		int c = s.ship[0][kCorvette];
		const AsteroidDef& rock = map.asteroids[0];
		// Too close to brake: it is 40 m off the surface.
		s.put(c, Vec3{rock.center.x, rock.center.y, rock.center.z - rock.radius - hulls[kCorvette].length * 0.5 - 40}, b3Vec3{0, 0, 60});
		float h0 = s.b.shipSystems(c).structure;
		for (int t = 0; t < 30 * 40 && s.b.totals().impacts == 0; ++t) s.b.step();
		std::printf("corvette into a rock at 60 m/s: %ld impacts, structure %.0f -> %.0f\n", s.b.totals().impacts, h0,
					s.b.shipSystems(c).structure);
		Check(s.b.totals().impacts > 0 && s.b.shipSystems(c).structure < h0, "hitting an asteroid damages the ship");
	}
	{
		// Same distance, open space vs inside the nebula.
		Scene s(hulls, map, false);
		const NebulaDef& n = map.nebulae[0];
		int w = s.ship[0][kFrigate], t = s.ship[1][kFrigate];
		float range = 0;
		for (const ModuleDef& m : hulls[kFrigate].modules)
			if (m.type == ModuleType::Sensor) range = std::max(range, m.range);
		const double d = 0.6 * range;
		s.put(w, Vec3{n.center.x - n.radius - d - 1000, 0, 200000});
		s.put(t, Vec3{n.center.x - n.radius - 1000, 0, 200000});
		for (int k = 0; k < Battle::kSenseEvery + 1; ++k) s.b.step();
		bool open = s.b.tracks(0)[t].fresh;
		s.put(w, Vec3{n.center.x - n.radius - 2000, 0, 0});  // just outside the cloud
		s.put(t, Vec3{n.center.x - n.radius - 2000 + d, 0, 0});  // the same distance away, inside it
		for (int k = 0; k < 30 * 31; ++k) s.b.step();
		bool cloud = s.b.tracks(0)[t].known;
		std::printf("frigate at %.0f km: seen in open space %d, seen inside the nebula %d\n", d / 1000, (int)open, (int)cloud);
		Check(open && !cloud, "a ship inside the nebula is hidden at a range it would be seen in the open");
	}
	{
		auto run = [&](int workers) {
			Battle::Settings st;
			st.shipsPerSide = 20;
			st.workers = workers;
			Battle b(st, hulls, &map);
			for (int i = 0; i < b.shipCount(); ++i) b.orderMove(i, Vec3{0, 0, b.shipSide(i) ? -30000.0 : 30000.0});
			for (int t = 0; t < 30 * 40; ++t) b.step();
			return b.stateHash();
		};
		uint64_t h1 = run(1), h2 = run(1), h4 = run(4);
		std::printf("hashes %016llx %016llx %016llx\n", (unsigned long long)h1, (unsigned long long)h2, (unsigned long long)h4);
		Check(h1 == h2 && h1 == h4, "determinism: fleets crossing the map IDENTICAL across repeats and workers");
	}

	std::printf("\n%s (%d failures)\n", g_failures ? "MAP TEST FAIL" : "MAP TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
