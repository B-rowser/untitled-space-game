// M0 spike: can Box3D v0.1.0 carry this game's simulation?
//
// Scenarios (each prints one result block):
//   fleet      300 ships from 10 m fighters to 1.5 km capitals, two fleets crossing in zero-g
//   debris     10,000 rock fragments (0.5-5 m) expanding from a wreck, plus the fleet flying through
//   handover   a ship crossing from one region world to the next, versus one big float world
//   determinism  the fleet+debris run repeated and with different worker counts; state hashes compared
//
// Usage: m0_spike [--units N] [--workers N] [--ticks N] [--debris N] [--damping X] [--scenario NAME] [--quick]
// --units sets Box3D's lengthUnitsPerMeter (process-wide, so one value per run).

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "usg/physics_world.h"

using namespace usg;

namespace {

// splitmix64: our own RNG so results never depend on the C library.
struct Rng {
	uint64_t s;
	explicit Rng(uint64_t seed) : s(seed) {}
	uint64_t next() {
		uint64_t z = (s += 0x9e3779b97f4a7c15ull);
		z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
		z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
		return z ^ (z >> 31);
	}
	double uniform(double lo, double hi) { return lo + (hi - lo) * (double)(next() >> 11) * (1.0 / 9007199254740992.0); }
};

struct Options {
	float units = 1.0f;
	int workers = 1;
	int ticks = 900;  // 30 s at 30 Hz
	int debris = 10000;
	float debrisDamping = 0.0f;
	std::string scenario = "all";
	bool quick = false;
	std::string recordPath;  // writes a replay for the web viewer
};

constexpr float kDt = 1.0f / 30.0f;
constexpr int kSubSteps = 4;

struct ShipClass {
	const char* name;
	int count;
	float length;     // m
	float accel;      // m/s^2
	float maxSpeed;   // m/s
};

// Mix chosen to stress the mass ratio: a 10 m fighter is ~1 t, a 1.5 km capital is ~3 million t.
const ShipClass kClasses[] = {
	{"fighter", 100, 12.0f, 60.0f, 220.0f},
	{"corvette", 30, 40.0f, 25.0f, 120.0f},
	{"frigate", 14, 120.0f, 10.0f, 70.0f},
	{"cruiser", 5, 450.0f, 3.0f, 40.0f},
	{"capital", 1, 1500.0f, 1.0f, 25.0f},
};  // per side: 150 ships, 300 total

constexpr float kHullDensity = 100.0f;  // kg/m^3 averaged over a mostly hollow hull

std::vector<BoxPart> ShipParts(float L) {
	return {
		{{0.12f * L, 0.08f * L, 0.40f * L}, {0, 0, 0}, kHullDensity},              // main hull
		{{0.15f * L, 0.10f * L, 0.06f * L}, {0, 0, -0.44f * L}, kHullDensity},     // engine block
		{{0.04f * L, 0.05f * L, 0.08f * L}, {0, 0.13f * L, 0.05f * L}, kHullDensity},  // bridge tower
		{{0.03f * L, 0.03f * L, 0.20f * L}, {0.17f * L, 0, 0}, kHullDensity},      // port pod
		{{0.03f * L, 0.03f * L, 0.20f * L}, {-0.17f * L, 0, 0}, kHullDensity},     // starboard pod
	};
}

struct Ship {
	BodyHandle body;
	const ShipClass* cls;
	Vec3 target;
	float mass;
	b3Vec3 inertia;
};

b3Vec3 Rotate(b3Quat q, b3Vec3 v) {
	return b3RotateVector(q, v);
}

// Simple autopilot: thrust toward the target up to max speed, torque to face the velocity goal.
void Steer(PhysicsWorld& w, Ship& s) {
	BodyState st = w.state(s.body);
	b3Vec3 to = {(float)(s.target.x - st.globalPosition.x), (float)(s.target.y - st.globalPosition.y),
				 (float)(s.target.z - st.globalPosition.z)};
	float dist = b3Length(to);
	b3Vec3 dir = dist > 1.0f ? b3MulSV(1.0f / dist, to) : b3Vec3{0, 0, 0};
	b3Vec3 desiredV = b3MulSV(s.cls->maxSpeed, dir);
	b3Vec3 dv = b3Sub(desiredV, st.linearVelocity);
	float dvLen = b3Length(dv);
	if (dvLen > 0.01f) {
		float a = std::min(s.cls->accel, dvLen / kDt);
		w.applyForce(s.body, b3MulSV(s.mass * a / dvLen, dv));
	}
	b3Vec3 fwd = Rotate(st.rotation, b3Vec3{0, 0, 1});
	b3Vec3 err = b3Cross(fwd, dir);
	b3Vec3 w0 = st.angularVelocity;
	b3Vec3 torque = {s.inertia.x * (2.0f * err.x - 2.0f * w0.x), s.inertia.y * (2.0f * err.y - 2.0f * w0.y),
					 s.inertia.z * (2.0f * err.z - 2.0f * w0.z)};
	w.applyTorque(s.body, torque);
}

std::vector<Ship> SpawnFleets(PhysicsWorld& w, Rng& rng) {
	std::vector<Ship> ships;
	for (int side = 0; side < 2; ++side) {
		double z0 = side == 0 ? -2500.0 : 2500.0;
		double zTarget = -z0;
		b3Quat facing = side == 0 ? b3Quat_identity : b3MakeQuatFromAxisAngle(b3Vec3{0, 1, 0}, B3_PI);
		for (const ShipClass& c : kClasses) {
			double spread = c.length > 400 ? 900.0 : 1200.0;
			for (int i = 0; i < c.count; ++i) {
				BodyState st{};
				st.globalPosition = {rng.uniform(-spread, spread), rng.uniform(-spread * 0.5, spread * 0.5),
									 z0 + (side == 0 ? -1.0 : 1.0) * rng.uniform(0, 800)};
				st.rotation = facing;
				Ship s;
				s.cls = &c;
				s.body = w.createCompound(st, ShipParts(c.length), 0.0f, 0.0f, true);
				s.target = {st.globalPosition.x * 0.3, st.globalPosition.y * 0.3, zTarget};
				s.mass = w.mass(s.body);
				s.inertia = w.rotationalInertiaDiagonal(s.body);
				ships.push_back(s);
			}
		}
	}
	return ships;
}

struct DebrisSet {
	std::vector<b3HullData*> templates;
	std::vector<BodyHandle> bodies;
	~DebrisSet() {
		for (b3HullData* h : templates) b3DestroyHull(h);
	}
};

// A destroyed cruiser's worth of fragments: an expanding shell of rocks around the battle centre.
void SpawnDebris(PhysicsWorld& w, Rng& rng, int count, float damping, DebrisSet& out) {
	const float radii[] = {0.5f, 0.8f, 1.2f, 1.8f, 2.5f, 3.5f, 5.0f};
	for (float r : radii) out.templates.push_back(b3CreateRock(r));
	for (int i = 0; i < count; ++i) {
		// position inside a 600 m ball, velocity mostly outward 2-40 m/s
		b3Vec3 d;
		double len;
		do {
			d = {(float)rng.uniform(-1, 1), (float)rng.uniform(-1, 1), (float)rng.uniform(-1, 1)};
			len = b3Length(d);
		} while (len > 1.0 || len < 0.05);
		double radius = 600.0 * std::cbrt(rng.uniform(0.0, 1.0));
		b3Vec3 n = b3MulSV((float)(1.0 / len), d);
		BodyState st{};
		st.globalPosition = {n.x * radius, n.y * radius, n.z * radius};
		st.rotation = b3Quat_identity;
		st.linearVelocity = b3MulSV((float)rng.uniform(2.0, 40.0), n);
		st.angularVelocity = {(float)rng.uniform(-1, 1), (float)rng.uniform(-1, 1), (float)rng.uniform(-1, 1)};
		int t = (int)(rng.next() % (sizeof radii / sizeof radii[0]));
		out.bodies.push_back(w.createHull(st, out.templates[t], 2500.0f, damping));
	}
}

struct Timing {
	std::vector<double> ms;
	void add(double v) { ms.push_back(v); }
	double avg() const {
		double s = 0;
		for (double v : ms) s += v;
		return ms.empty() ? 0 : s / ms.size();
	}
	double pct(double p) const {
		if (ms.empty()) return 0;
		std::vector<double> c = ms;
		std::sort(c.begin(), c.end());
		return c[std::min(c.size() - 1, (size_t)(p * (c.size() - 1)))];
	}
	double max() const { return ms.empty() ? 0 : *std::max_element(ms.begin(), ms.end()); }
};

double NowMs() {
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct RunResult {
	uint64_t hash = 0;
	Timing physics;
	Timing total;
	int bodies = 0;
	int peakContacts = 0;
	int finalAwake = 0;
	long hitEvents = 0;
	bool finite = true;
};


// Replay format for tools/viewer (little-endian):
//   replay.json  {dt, frames, posScale, ships:[{side, cls, len}], classes:[...], debris:{count, radii}}
//   replay.bin   per frame: ships (int16 x,y,z at posScale m; int16 quat x,y,z,w at 1/32767),
//                debris (int16 x,y,z), uint16 hitCount, hits (int16 x,y,z)
struct Recorder {
	static constexpr int kEvery = 6;  // 5 frames per second at 30 Hz
	static constexpr double kPosScale = 0.5;
	std::vector<uint8_t> bin;
	std::vector<Vec3> hits;
	int frames = 0;
	void put16(double v) {
		long q = std::lround(v);
		q = std::max(-32767L, std::min(32767L, q));
		int16_t x = (int16_t)q;
		uint8_t b[2];
		std::memcpy(b, &x, 2);
		bin.push_back(b[0]);
		bin.push_back(b[1]);
	}
	void putPos(const Vec3& p) {
		put16(p.x / kPosScale);
		put16(p.y / kPosScale);
		put16(p.z / kPosScale);
	}
	void frame(PhysicsWorld& w, const std::vector<Ship>& ships, const std::vector<BodyHandle>& debris) {
		for (const Ship& s : ships) {
			BodyState st = w.state(s.body);
			putPos(st.globalPosition);
			put16(st.rotation.v.x * 32767.0);
			put16(st.rotation.v.y * 32767.0);
			put16(st.rotation.v.z * 32767.0);
			put16(st.rotation.s * 32767.0);
		}
		for (BodyHandle d : debris) putPos(w.state(d).globalPosition);
		size_t n = std::min<size_t>(hits.size(), 65535);
		uint16_t c = (uint16_t)n;
		bin.push_back((uint8_t)(c & 0xff));
		bin.push_back((uint8_t)(c >> 8));
		for (size_t i = 0; i < n; ++i) putPos(hits[i]);
		hits.clear();
		++frames;
	}
	void write(const std::string& path, const std::vector<Ship>& ships, int debrisCount) {
		std::string binPath = path + ".bin", jsonPath = path + ".json";
		FILE* f = std::fopen(binPath.c_str(), "wb");
		std::fwrite(bin.data(), 1, bin.size(), f);
		std::fclose(f);
		f = std::fopen(jsonPath.c_str(), "w");
		std::fprintf(f, "{\"dt\":%.6f,\"frames\":%d,\"posScale\":%.3f,\"debris\":%d,\"classes\":[", kDt * kEvery, frames,
					 kPosScale, debrisCount);
		for (size_t i = 0; i < sizeof kClasses / sizeof kClasses[0]; ++i)
			std::fprintf(f, "%s{\"name\":\"%s\",\"len\":%.1f}", i ? "," : "", kClasses[i].name, kClasses[i].length);
		std::fprintf(f, "],\"ships\":[");
		for (size_t i = 0; i < ships.size(); ++i)
			std::fprintf(f, "%s[%d,%d]", i ? "," : "", i < ships.size() / 2 ? 0 : 1, (int)(ships[i].cls - kClasses));
		std::fprintf(f, "]}\n");
		std::fclose(f);
		std::printf("recorded %d frames, %zu bytes -> %s\n", frames, bin.size(), binPath.c_str());
	}
};

RunResult RunBattle(const Options& o, bool withShips, int debrisCount, int workers, Recorder* rec = nullptr) {
	PhysicsWorld w(WorldSettings{{0, 0, 0}, workers, true});
	Rng rng(42);
	std::vector<Ship> ships;
	if (withShips) ships = SpawnFleets(w, rng);
	DebrisSet debris;
	if (debrisCount > 0) SpawnDebris(w, rng, debrisCount, o.debrisDamping, debris);

	RunResult r;
	if (rec) rec->frame(w, ships, debris.bodies);
	for (int t = 0; t < o.ticks; ++t) {
		double t0 = NowMs();
		for (Ship& s : ships) Steer(w, s);
		double t1 = NowMs();
		w.step(kDt, kSubSteps);
		double t2 = NowMs();
		r.physics.add(t2 - t1);
		r.total.add(t2 - t0);
		r.peakContacts = std::max(r.peakContacts, w.contactCount());
		r.hitEvents += w.hitEventCount();
		if (rec) {
			w.hitPoints(2.0f, rec->hits);
			if ((t + 1) % Recorder::kEvery == 0) rec->frame(w, ships, debris.bodies);
		}
	}
	if (rec) rec->write(o.recordPath, ships, (int)debris.bodies.size());
	r.hash = w.stateHash();
	r.bodies = w.bodyCount();
	r.finalAwake = w.awakeBodyCount();
	for (Ship& s : ships) {
		BodyState st = w.state(s.body);
		if (!std::isfinite(st.globalPosition.x) || !std::isfinite(st.linearVelocity.x)) r.finite = false;
	}
	return r;
}

void PrintRun(const char* label, const RunResult& r) {
	std::printf("%-28s bodies=%6d  step avg=%7.2f ms  p95=%7.2f  max=%7.2f  | tick avg=%7.2f  peakContacts=%6d  "
				"awakeAtEnd=%6d  hitEvents=%ld  finite=%s  hash=%016" PRIx64 "\n",
				label, r.bodies, r.physics.avg(), r.physics.pct(0.95), r.physics.max(), r.total.avg(), r.peakContacts,
				r.finalAwake, r.hitEvents, r.finite ? "yes" : "NO", r.hash);
}

// Region handover: a ship travels 30 km along +x at 150 m/s with no forces.
// A: one world with its origin at 0 (float positions reach 30 km).
// B: three region worlds 10 km apart, ship handed over at each boundary, worlds stepped in parallel.
// Error is measured against the exact trajectory x = x0 + v t.
void RunHandover(const Options& o) {
	const double v = 150.0;
	const double x0 = 0.0;
	const int ticks = (int)(30000.0 / v / kDt);  // 6000 ticks

	auto makeShip = [&](PhysicsWorld& w, double gx, b3Vec3 vel, b3Vec3 angVel, b3Quat rot) {
		BodyState st{};
		st.globalPosition = {gx, 0.0, 0.0};
		st.rotation = rot;
		st.linearVelocity = vel;
		st.angularVelocity = angVel;
		return w.createCompound(st, ShipParts(120.0f), 0.0f, 0.0f, false);
	};

	// A: single world
	double maxErrA = 0;
	{
		PhysicsWorld w(WorldSettings{{0, 0, 0}, 1, false});
		BodyHandle b = makeShip(w, x0, {(float)v, 0, 0}, {0, 0, 0}, b3Quat_identity);
		for (int t = 1; t <= ticks; ++t) {
			w.step(kDt, kSubSteps);
			double exact = x0 + v * kDt * t;
			maxErrA = std::max(maxErrA, std::fabs(w.state(b).globalPosition.x - exact));
		}
	}

	// B: regions centred at 5, 15, 25 km; boundaries at 10 and 20 km.
	double maxErrB = 0;
	int handovers = 0;
	{
		std::vector<PhysicsWorld*> regions;
		for (int i = 0; i < 3; ++i) regions.push_back(new PhysicsWorld(WorldSettings{{5000.0 + 10000.0 * i, 0, 0}, 1, false}));
		// a few drifting rocks in each region so every world does real work in parallel
		for (PhysicsWorld* r : regions) {
			Rng rng(7);
			for (int i = 0; i < 200; ++i) {
				BodyState st{};
				st.globalPosition = {r->origin().x + rng.uniform(-3000, 3000), 2000 + rng.uniform(0, 1000), 0};
				st.rotation = b3Quat_identity;
				st.linearVelocity = {(float)rng.uniform(-5, 5), 0, 0};
				r->createCompound(st, {{{2, 2, 2}, {0, 0, 0}, 2500.0f}}, 0, 0, false);
			}
		}
		int cur = 0;
		BodyHandle b = makeShip(*regions[0], x0, {(float)v, 0, 0}, {0, 0, 0}, b3Quat_identity);
		for (int t = 1; t <= ticks; ++t) {
			std::vector<std::thread> th;
			for (PhysicsWorld* r : regions) th.emplace_back([r] { r->step(kDt, kSubSteps); });
			for (auto& x : th) x.join();
			BodyState st = regions[cur]->state(b);
			double boundary = 10000.0 * (cur + 1);
			if (cur < 2 && st.globalPosition.x > boundary) {
				regions[cur]->destroy(b);
				++cur;
				b = makeShip(*regions[cur], st.globalPosition.x, st.linearVelocity, st.angularVelocity, st.rotation);
				++handovers;
				st = regions[cur]->state(b);
			}
			double exact = x0 + v * kDt * t;
			maxErrB = std::max(maxErrB, std::fabs(st.globalPosition.x - exact));
		}
		for (PhysicsWorld* r : regions) delete r;
	}

	std::printf("handover: 30 km at 150 m/s (%d ticks)\n", ticks);
	std::printf("  one world, origin at 0 : max position error %.4f m\n", maxErrA);
	std::printf("  3 regions, %d handovers: max position error %.4f m (worlds stepped on 3 threads)\n", handovers, maxErrB);
	(void)o;
}

}  // namespace

int main(int argc, char** argv) {
	Options o;
	for (int i = 1; i < argc; ++i) {
		auto arg = [&](const char* n) { return std::strcmp(argv[i], n) == 0 && i + 1 < argc; };
		if (arg("--units")) o.units = (float)std::atof(argv[++i]);
		else if (arg("--workers")) o.workers = std::atoi(argv[++i]);
		else if (arg("--ticks")) o.ticks = std::atoi(argv[++i]);
		else if (arg("--debris")) o.debris = std::atoi(argv[++i]);
		else if (arg("--damping")) o.debrisDamping = (float)std::atof(argv[++i]);
		else if (arg("--scenario")) o.scenario = argv[++i];
		else if (arg("--record")) o.recordPath = argv[++i];
		else if (std::strcmp(argv[i], "--quick") == 0) o.quick = true;
		else {
			std::fprintf(stderr, "unknown argument %s\n", argv[i]);
			return 2;
		}
	}
	if (o.quick) {
		o.ticks = 150;
		o.debris = 2000;
	}
	ConfigurePhysics(PhysicsGlobals{o.units});
	std::printf("M0 spike  units=%.1f  workers=%d  ticks=%d  debris=%d  debrisDamping=%.3f  hw_threads=%u\n", o.units,
				o.workers, o.ticks, o.debris, o.debrisDamping, std::thread::hardware_concurrency());

	if (!o.recordPath.empty()) {
		Recorder rec;
		PrintRun("recorded fleet + debris", RunBattle(o, true, o.debris, o.workers, &rec));
		return 0;
	}
	bool all = o.scenario == "all";
	if (all || o.scenario == "fleet") {
		PrintRun("fleet (300 ships)", RunBattle(o, true, 0, o.workers));
	}
	if (all || o.scenario == "debris") {
		PrintRun("debris only", RunBattle(o, false, o.debris, o.workers));
		PrintRun("fleet + debris", RunBattle(o, true, o.debris, o.workers));
	}
	if (all || o.scenario == "handover") {
		RunHandover(o);
	}
	if (all || o.scenario == "determinism") {
		RunResult a = RunBattle(o, true, o.debris, o.workers);
		RunResult b = RunBattle(o, true, o.debris, o.workers);
		RunResult c = RunBattle(o, true, o.debris, 1);
		RunResult d = RunBattle(o, true, o.debris, 4);
		std::printf("determinism: run1=%016" PRIx64 " run2=%016" PRIx64 " workers1=%016" PRIx64 " workers4=%016" PRIx64
					"  -> %s\n",
					a.hash, b.hash, c.hash, d.hash,
					(a.hash == b.hash && c.hash == d.hash && a.hash == c.hash) ? "IDENTICAL" : "MISMATCH");
	}
	// The last line is a single hash that CI compares across Windows, Linux and macOS.
	if (all || o.scenario == "determinism" || o.scenario == "hash") {
		std::printf("CROSS_PLATFORM_HASH=%016" PRIx64 "\n", RunBattle(o, true, o.debris, 1).hash);
	}
	return 0;
}
