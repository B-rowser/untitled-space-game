// Flight test: Newtonian flight and the cruise torch (docs/flight.md). Ships keep their momentum,
// stop only by burning, flip end for end to brake, fly in all three axes, respect a move order's
// speed cap, and cross the map on the torch, which glows on thermal and can be shot at.
// Exits non-zero on failure.
//
//   flight_test [--data game/data/ships]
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

enum { kFighter, kCorvette, kFrigate, kCruiser, kCapital };

struct Scene {
	Battle b;
	int ship[2][5];
	explicit Scene(const std::vector<HullDef>& hulls, const MapDef* map = nullptr) : b(Settings(), hulls, map) {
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
	float speed(int i) { return b3Length(b.shipView(i).velocity); }
	float noseAlongVelocity(int i) {  // cos of the angle between nose and velocity
		ShipView v = b.shipView(i);
		float sp = b3Length(v.velocity);
		if (sp < 1e-3f) return 0;
		return b3Dot(b3RotateVector(v.rotation, b3Vec3{0, 0, 1}), b3MulSV(1.0f / sp, v.velocity));
	}
};

int main(int argc, char** argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	fs::path dir = "game/data/ships";
	for (int i = 1; i + 1 < argc; ++i)
		if (std::string(argv[i]) == "--data") dir = argv[++i];
	std::vector<HullDef> hulls = LoadHulls(dir);
	using C = Battle::Cruise;

	// --- momentum ----------------------------------------------------------------------------------
	{
		Scene s(hulls);
		int f = s.ship[0][kFrigate];
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{3000, -1500, 800});
		s.b.setRunCold(f, true);  // no order, cold: nothing should touch its velocity
		for (int k = 0; k < 30 * 60; ++k) s.b.step();
		ShipView v = s.b.shipView(f);
		std::printf("coasting cold after 60 s: v = (%.1f, %.1f, %.1f), %.0f km out\n", v.velocity.x, v.velocity.y, v.velocity.z,
					s.dist(f, Vec3{0, 0, 0}) / 1000);
		Check(std::fabs(v.velocity.x - 3000) < 1 && std::fabs(v.velocity.y + 1500) < 1 && std::fabs(v.velocity.z - 800) < 1,
			  "a coasting ship keeps its velocity (no drag, no 400 m/s cap)");
		Check(std::fabs(s.dist(f, Vec3{0, 0, 0}) - 60 * std::sqrt(3000.0 * 3000 + 1500.0 * 1500 + 800.0 * 800)) < 200,
			  "... and covers the distance that velocity gives");
	}
	{
		// Stop from 1.5 km/s: it has to burn the speed off, flipping to use its main engines.
		Scene s(hulls);
		int f = s.ship[0][kFrigate];
		const float a = hulls[kFrigate].accel;
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 1500});  // nose along the velocity
		s.b.orderStop(f);
		float minCos = 1;
		int t = 0;
		for (; t < 30 * 600 && s.speed(f) > 1.0f; ++t) {
			s.b.step();
			if (s.speed(f) > 100) minCos = std::min(minCos, s.noseAlongVelocity(f));
		}
		double run = s.dist(f, Vec3{0, 0, 0});
		std::printf("stop from 1.5 km/s: %.0f s, %.1f km, nose vs velocity down to %.2f (frigate %.1f m/s2)\n", t / 30.0, run / 1000,
					minCos, a);
		Check(t / 30.0 > 1500 / (a * 1.1) && t / 30.0 < 1500 / a + 60, "stopping takes a burn: about v / a seconds");
		Check(run > 1500.0 * 1500.0 / (2 * a * 1.1), "and it slides on at least v^2 / 2a before it stops");
		Check(minCos < -0.9f, "it flips end for end and brakes on its main engines");
	}

	// --- full three-axis moves -------------------------------------------------------------------
	{
		Scene s(hulls);
		int c = s.ship[0][kCorvette];
		const Vec3 goals[] = {{0, 12000, 0}, {0, 12000, -9000}, {7000, -3000, -2000}};
		Vec3 from{0, 0, 0};
		s.b.placeShip(c, from, b3Quat_identity, b3Vec3{0, 0, 0});
		bool ok = true;
		for (const Vec3& g : goals) {
			s.b.orderMove(c, g);
			int t = 0;
			for (; t < 30 * 300 && (s.dist(c, g) > 60 || s.speed(c) > 2); ++t) s.b.step();
			std::printf("corvette to (%.0f, %.0f, %.0f): %.0f s, %.0f m off, %.1f m/s\n", g.x, g.y, g.z, t / 30.0, s.dist(c, g), s.speed(c));
			ok = ok && s.dist(c, g) < 60 && s.speed(c) < 2;
		}
		Check(ok, "moves straight up, down and diagonally arrive and stop");
	}
	{
		// Drift across the course is cancelled: a ship sliding sideways at 300 m/s still arrives.
		Scene s(hulls);
		int f = s.ship[0][kFrigate];
		const Vec3 g{0, 0, 20000};
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{300, 0, 0});
		s.b.orderMove(f, g);
		int t = 0;
		for (; t < 30 * 600 && (s.dist(f, g) > 150 || s.speed(f) > 2); ++t) s.b.step();
		std::printf("frigate with 300 m/s sideways drift: %.0f s, %.0f m off\n", t / 30.0, s.dist(f, g));
		Check(s.dist(f, g) < 150 && s.speed(f) < 2, "sideways drift is burned off and the ship still arrives");
	}
	{
		// A speed cap on the order: never faster than it, and faster than combat speed is allowed.
		Scene s(hulls);
		int f = s.ship[0][kCorvette];
		const Vec3 g{0, 0, 25000};
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.orderMove(f, g, 600);
		float top = 0;
		int t = 0;
		for (; t < 30 * 300 && (s.dist(f, g) > 60 || s.speed(f) > 2); ++t) {
			s.b.step();
			top = std::max(top, s.speed(f));
		}
		std::printf("corvette, cap 600 m/s: top %.0f m/s, arrived in %.0f s\n", top, t / 30.0);
		Check(top > 550 && top < 615 && s.dist(f, g) < 60, "a move order's speed cap is the top speed (above combat speed)");
		Check(s.b.shipCruise(f) == C::Off, "a 25 km move does not use the cruise drive");
	}

	// --- cruise torch ----------------------------------------------------------------------------
	{
		Scene s(hulls);
		int f = s.ship[0][kFrigate];
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		const Vec3 goal{0, 0, 300000};
		s.b.orderMove(f, goal);
		s.b.step();
		Check(s.b.shipCruise(f) == C::Spooling, "a 300 km move order spools the cruise drive");
		int t = 1;
		for (; t < 30 * 20 && s.b.shipCruise(f) != C::Cruising; ++t) s.b.step();
		Check(s.b.shipCruise(f) == C::Cruising && std::fabs(t / 30.0 - Battle::kCruiseSpool) < 0.5, "drive engages after the spool time");
		for (int k = 0; k < 30 * 10; ++k, ++t) s.b.step();
		ShipView v = s.b.shipView(f);
		std::printf("10 s on the torch: %.0f m/s, %.1f g\n", b3Length(v.velocity), s.b.shipAccel(f) / 9.81);
		Check(s.b.shipAccel(f) > 2.5 * hulls[kFrigate].accel, "the torch pushes far harder than the frigate's own engines");

		// The enemy capital, 500 km away, sees the torch on thermal.
		int cap = s.ship[1][kCapital];
		s.b.placeShip(cap, Vec3{500000, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		for (int k = 0; k < Battle::kSenseEvery * Battle::kWarmSenseEvery; ++k, ++t) s.b.step();  // out of contact: sweeps once a second
		std::printf("heat on the torch %.0f GW\n", s.b.shipHeat(f) / 1e9);
		Check(s.b.tracks(1)[f].fresh && s.b.tracks(1)[f].bands & 2, "the torch is seen on thermal from 500 km");

		// Still in the physics world: a shot hits it.
		v = s.b.shipView(f);
		FireResult r = s.b.fire(Vec3{v.position.x - 3000, v.position.y, v.position.z}, b3Vec3{1, 0, 0}, Shot{1.0f, 1.0f});
		Check(r.ship == f, "a ship on the torch can be shot at");

		float top = 0, minCos = 1;
		for (; t < 30 * 600 && (s.dist(f, goal) > 100 || s.speed(f) > 2); ++t) {
			s.b.step();
			top = std::max(top, s.speed(f));
			if (s.speed(f) > 500) minCos = std::min(minCos, s.noseAlongVelocity(f));
		}
		std::printf("300 km: arrived after %.0f s, top %.0f m/s, %.0f m off, nose vs velocity down to %.2f\n", t / 30.0, top, s.dist(f, goal),
					minCos);
		Check(top > 2000, "it reaches km/s speeds");
		Check(minCos < -0.9f, "it flips and brakes on the torch");
		Check(s.dist(f, goal) < 100 && s.speed(f) < 2 && t / 30.0 < 300, "300 km crossed and stopped within five minutes");
		Check(s.b.shipCruise(f) == C::Off, "the drive disengages on arrival");
	}
	{
		Scene s(hulls);
		int f = s.ship[0][kCorvette];
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.orderMove(f, Vec3{0, 0, 400000});
		for (int k = 0; k < 30 * 40; ++k) s.b.step();
		float before = s.speed(f);
		Check(s.b.shipCruise(f) == C::Cruising && before > 500, "a long move cruises");
		// Go dark: running cold cuts the torch, and the ship coasts on at the speed it had.
		s.b.setRunCold(f, true);
		for (int k = 0; k < 30 * 20; ++k) s.b.step();
		std::printf("corvette at %.0f m/s goes cold: %.0f m/s 20 s later, heat %.2f GW\n", before, s.speed(f), s.b.shipHeat(f) / 1e9);
		Check(s.b.shipCruise(f) == C::Off && s.speed(f) > before * 0.95f, "going cold cuts the torch; the ship coasts on, not stopping");
		s.b.setRunCold(f, false);
		s.b.orderStop(f);
		s.b.step();
		Check(s.b.shipCruise(f) == C::Off && s.speed(f) > before - 30, "a stop order cuts the drive but not the momentum");
		s.b.setRunCold(f, true);
		s.b.orderMove(f, Vec3{0, 0, -400000});
		s.b.step();
		Check(s.b.shipCruise(f) == C::Off, "running cold, the drive will not spool");
	}
	// --- crew g-limits ----------------------------------------------------------------------------
	{
		// On the torch the autopilot holds the frigate to its crew's tolerance: nobody dies.
		Scene s(hulls);
		int f = s.ship[0][kFrigate];
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.orderMove(f, Vec3{0, 0, 400000});
		float worst = 0;
		for (int k = 0; k < 30 * 90; ++k) {
			s.b.step();
			worst = std::max(worst, s.b.shipG(f));
		}
		std::printf("frigate on the torch: up to %.2f g (tolerance %.1f), crew %d of %d\n", worst, s.b.shipGTolerance(f), s.b.shipCrew(f),
					s.b.shipCrewMax(f));
		Check(worst > 2.9f && worst <= s.b.shipGTolerance(f) * 1.001f, "the torch burn is held to the crew's g tolerance");
		Check(s.b.shipCrew(f) == s.b.shipCrewMax(f) && s.b.totals().gDeaths == 0, "... and costs no lives");
	}
	{
		// An emergency burn at twice the tolerance gets there sooner and kills crew.
		Scene s(hulls);
		int f = s.ship[0][kFrigate];
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.setGLimit(f, 2.0f);
		s.b.orderMove(f, Vec3{0, 0, 400000});
		float worst = 0;
		for (int k = 0; k < 30 * 90; ++k) {
			s.b.step();
			worst = std::max(worst, s.b.shipG(f));
		}
		std::printf("frigate on an emergency burn: up to %.2f g, crew %d of %d, %ld killed by g\n", worst, s.b.shipCrew(f), s.b.shipCrewMax(f),
					s.b.totals().gDeaths);
		Check(worst > s.b.shipGTolerance(f) * 1.5f, "an emergency burn goes past the tolerance");
		Check(s.b.totals().gDeaths > 0 && s.b.shipCrew(f) < s.b.shipCrewMax(f) && !s.b.shipWrecked(f), "and kills some of the crew");
	}
	{
		Check(hulls[kFighter].gTolerance > 4 * hulls[kFrigate].gTolerance, "fighter crews take far more g than big-ship crews");
		Check(Battle::kCruiseAccel / Battle::kG > hulls[kFrigate].gTolerance, "the torch can out-push a big ship's crew");
	}
	{
		Scene s(hulls);
		int f = s.ship[0][kFighter];
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.orderMove(f, Vec3{0, 0, 200000});
		s.b.step();
		Check(s.b.shipCruise(f) == C::Off, "a fighter's own engines beat the torch: it never spools");
	}
	{
		// Fighters: crews in acceleration couches, engines and thrusters built for hard manoeuvres.
		auto turnAround = [&](int kind, float& seconds, float& peakG) {
			Scene s(hulls);
			int f = s.ship[0][kind];
			s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
			s.b.orderMove(f, Vec3{0, 0, -20000});  // dead astern
			seconds = 0;
			peakG = 0;
			for (int t = 0; t < 30 * 60; ++t) {
				s.b.step();
				peakG = std::max(peakG, s.b.shipG(f));
				ShipView v = s.b.shipView(f);
				if (seconds == 0 && b3RotateVector(v.rotation, b3Vec3{0, 0, 1}).z < -0.95f) seconds = (t + 1) / 30.0f;
			}
		};
		float tF, gF, tR, gR;
		turnAround(kFighter, tF, gF);
		turnAround(kFrigate, tR, gR);
		std::printf("about-face: fighter %.1f s, peak %.1f g; frigate %.1f s, peak %.1f g\n", tF, gF, tR, gR);
		Check(tF > 0 && tF < 2.0f && tR > 3 * tF, "a fighter turns end for end in under two seconds, far faster than a frigate");
		Check(gF > 15 && gF <= hulls[kFighter].gTolerance * 1.001f && gF > 10 * gR, "a fighter pulls over 15 g, within its crew's tolerance");
	}
	// --- Attack runs: fly past and brake nose-on -------------------------------------------------
	bool circles = false;
	auto attackRun = [&](double range, bool& flyPast, double& beyond, float& noseOn, double& dist, float& speed) {
		Scene s(hulls);
		int f = s.ship[0][kFrigate], e = s.ship[1][kCapital];
		s.b.placeShip(f, Vec3{0, 0, 0}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.placeShip(e, Vec3{0, 0, range}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.step();
		s.b.orderAttack(f, e);
		s.b.step();
		flyPast = s.b.shipFlyPast(f);
		for (int t = 0; t < 30 * 600 && s.b.shipOrbiting(f) < 0; ++t) s.b.step();
		circles = s.b.shipOrbiting(f) == e;
		for (int t = 0; t < 30 * 20; ++t) s.b.step();  // settle and bring the guns round
		ShipView v = s.b.shipView(f), ev = s.b.shipView(e);
		beyond = v.position.z - ev.position.z;
		b3Vec3 to{(float)(ev.position.x - v.position.x), (float)(ev.position.y - v.position.y), (float)(ev.position.z - v.position.z)};
		dist = b3Length(to);
		noseOn = b3Dot(b3RotateVector(v.rotation, b3Vec3{0, 0, 1}), b3MulSV(1.0f / std::max((float)dist, 1.0f), to));
		speed = s.speed(f);
	};
	{
		bool fp;
		double beyond, dist;
		float nose, speed;
		attackRun(60000, fp, beyond, nose, dist, speed);
		std::printf("attack run from 60 km: fly past %d, ends %.1f km beyond, %.1f km off, nose on %.2f, %.1f m/s\n", (int)fp,
					beyond / 1000, dist / 1000, nose, speed);
		Check(fp && beyond > 0 && circles && speed < 1.2f * hulls[kFrigate].cruiseSpeed, "a long attack run flies past the target, brakes beyond it and circles");
		float gun = 0;
		for (const ModuleDef& m : hulls[kFrigate].modules)
			if (m.type == ModuleType::Gun) gun = std::max(gun, m.range);
		Check(nose > 0.8f && dist < gun, "it ends nose on, in gun range, its stern away from the target");
		attackRun(15000, fp, beyond, nose, dist, speed);
		std::printf("attack from 15 km: fly past %d, ends %.1f km short\n", (int)fp, -beyond / 1000);
		Check(!fp && beyond < 0 && circles, "a short attack closes from its own side, no fly-past, and circles");
	}

	// --- Hiding behind a rock ------------------------------------------------------------------
	{
		MapDef map;
		map.asteroids.push_back(AsteroidDef{Vec3{0, 0, 30000}, 3000});
		Scene s(hulls, &map);
		int f = s.ship[0][kFrigate], e = s.ship[1][kCapital];
		s.b.placeShip(f, Vec3{8000, 0, 22000}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.placeShip(e, Vec3{0, 0, 90000}, b3Quat_identity, b3Vec3{0, 0, 0});
		s.b.step();
		bool ok = s.b.orderHide(f);
		s.b.setRunCold(f, true);
		for (int t = 0; t < 30 * 240; ++t) s.b.step();
		ShipView v = s.b.shipView(f);
		const Vec3 rock{0, 0, 30000};
		double behind = rock.z - v.position.z, off = std::hypot(v.position.x, v.position.y);
		const Track& k = s.b.tracks(1)[f];
		std::printf("hide: order %d, %.1f km behind the rock's centre, %.0f m off its axis, %.1f m/s, enemy sees it %d\n", (int)ok,
					behind / 1000, off, s.speed(f), (int)(k.fresh && (k.bands & ~kSenseGrav)));
		Check(ok && behind > 3000 && off < 500 && s.speed(f) < 1.0f, "a hide order puts the rock between the ship and the enemy");
		Check(!k.fresh || !(k.bands & ~kSenseGrav), "behind the rock and running cold, only grav (through rock) still feels it");
		Check(s.b.shipHiding(f), "it stays on the hide order once there");
		s.b.placeShip(e, Vec3{60000, 0, 30000}, b3Quat_identity, b3Vec3{0, 0, 0});  // the enemy comes round
		for (int t = 0; t < 30 * 300; ++t) s.b.step();
		v = s.b.shipView(f);
		std::printf("enemy moved: hider now at x %.1f km, z %.1f km\n", v.position.x / 1000, v.position.z / 1000);
		Check(v.position.x < -3000 && std::fabs(v.position.z - rock.z) < 1500, "it follows the shadow round as the enemy moves");
		s.b.orderStop(f);
		Check(!s.b.shipHiding(f), "a stop order ends the hide");
	}
	{
		Scene s(hulls);  // no rocks: nothing to hide behind
		int f = s.ship[0][kFrigate];
		Check(!s.b.orderHide(f) && !s.b.shipHiding(f), "with no rock, a hide order is refused");
	}

	{
		auto run = [&](int workers) {
			Battle::Settings st;
			st.shipsPerSide = 20;
			st.debrisPieces = 2000;
			st.workers = workers;
			Battle b(st, hulls);
			for (int i = 0; i < b.shipCount(); ++i)
				b.orderMove(i, Vec3{(b.shipSide(i) ? 1 : -1) * 150000.0, (i % 3 - 1) * 20000.0, 0});
			for (int t = 0; t < 30 * 40; ++t) b.step();
			return b.stateHash();
		};
		uint64_t h1 = run(1), h2 = run(1), h4 = run(4);
		std::printf("hashes %016llx %016llx %016llx\n", (unsigned long long)h1, (unsigned long long)h2, (unsigned long long)h4);
		Check(h1 == h2 && h1 == h4, "determinism: fleets on the torch IDENTICAL across repeats and workers");
	}

	std::printf("\n%s (%d failures)\n", g_failures ? "FLIGHT TEST FAIL" : "FLIGHT TEST PASS", g_failures);
	return g_failures ? 1 : 0;
}
