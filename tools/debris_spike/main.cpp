// Debris catalogue spike: 1 million pieces kept forever, with Box3D only near ships.
//
// A 40 km field of drifting debris; 24 ships cross it on straight runs at 60-220 m/s for 2 minutes.
// Every few ticks each ship queries the catalogue for pieces whose path will enter its activation
// bubble, wakes them into Box3D, and pieces that end up clear of every ship are written back.
//
// Checks:
//   cost       per-tick time for catalogue work and for the Box3D step, awake count, grid build
//   missed     brute-force audit: any cold piece inside a ship's contact range is a miss
//   roundtrip  pieces woken and slept without being hit must still be on their original line
//   determinism  the whole run twice, comparing catalogue and world hashes
//
// Usage: debris_spike [--pieces N] [--ships N] [--seconds S] [--workers N] [--quick] [--record PATH]

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "usg/debris_catalogue.h"
#include "usg/physics_world.h"

using namespace usg;

namespace {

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
	int pieces = 1000000;
	int ships = 24;
	double seconds = 120;
	int workers = 4;
	bool quick = false;
	bool determinism = true;
};

constexpr float kDt = 1.0f / 30.0f;
constexpr int kSubSteps = 4;
constexpr int kQueryEvery = 6;          // ticks between activation queries (0.2 s)
constexpr double kFieldHalf = 20000.0;  // 40 km field
constexpr double kWakeMargin = 250.0;   // m beyond a ship's radius
constexpr double kSleepMargin = 600.0;  // hysteresis: sleep only when this far from every ship

double NowMs() {
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Ship {
	BodyHandle body;
	float length;
	float radius;
};

struct Result {
	double catalogueAvg = 0, catalogueMax = 0, stepAvg = 0, stepP95 = 0, stepMax = 0;
	int peakAwake = 0;
	long wakes = 0, sleeps = 0, missed = 0, audits = 0;
	int touched = 0, roundtripChecked = 0;
	double roundtripMaxErr = 0, roundtripNearErr = 0;
	int roundtripNear = 0;
	double initialBuildMs = 0, swapWaitMaxMs = 0, snapshotMaxMs = 0;
	int indexBuilds = 0;
	size_t indexEntries = 0, memory = 0;
	uint64_t catalogueHash = 0, worldHash = 0;
};

Result Run(const Options& o) {
	const float radii[] = {0.5f, 0.8f, 1.2f, 1.8f, 2.5f, 3.5f, 5.0f};
	std::vector<b3HullData*> shapes;
	for (float r : radii) shapes.push_back(b3CreateRock(r));

	// One region world centred on the field. (A full game would split this into region worlds.)
	PhysicsWorld world(WorldSettings{{0, 0, 0}, o.workers, true});
	DebrisCatalogue cat(DebrisCatalogue::Settings{}, shapes, 2500.0f);

	Rng rng(1234);
	for (int i = 0; i < o.pieces; ++i) {
		DebrisRecord r{};
		r.t0 = 0;
		for (int k = 0; k < 3; ++k) r.x0[k] = rng.uniform(-kFieldHalf, kFieldHalf);
		double sp = rng.uniform(0.5, 30.0);
		double u = rng.uniform(-1, 1), th = rng.uniform(0, 2 * B3_PI), q = std::sqrt(1 - u * u);
		r.v[0] = (float)(sp * q * std::cos(th));
		r.v[1] = (float)(sp * u);
		r.v[2] = (float)(sp * q * std::sin(th));
		r.q0[3] = 1.0f;
		for (int k = 0; k < 3; ++k) r.w[k] = (float)rng.uniform(-0.5, 0.5);
		r.shape = (uint16_t)(rng.next() % 7);
		r.radius = radii[r.shape];
		r.sourceShip = (uint32_t)(rng.next() % 500);
		cat.add(r);
	}
	std::vector<DebrisRecord> original(o.pieces);
	for (int i = 0; i < o.pieces; ++i) original[i] = cat.record(i);

	// Ships fly straight runs across the field through its centre region.
	std::vector<Ship> ships;
	const float lengths[] = {12, 40, 120, 450};
	for (int i = 0; i < o.ships; ++i) {
		float L = lengths[i % 4];
		double a = rng.uniform(0, 2 * B3_PI), e = rng.uniform(-0.4, 0.4);
		b3Vec3 dir = {(float)(std::cos(a) * std::cos(e)), (float)std::sin(e), (float)(std::sin(a) * std::cos(e))};
		double speed = L > 300 ? 60.0 : rng.uniform(120, 220);
		BodyState st{};
		double back = speed * o.seconds * 0.5;
		st.globalPosition = {-dir.x * back + rng.uniform(-3000, 3000), -dir.y * back + rng.uniform(-1500, 1500),
							 -dir.z * back + rng.uniform(-3000, 3000)};
		st.rotation = b3Quat_identity;
		st.linearVelocity = b3MulSV((float)speed, dir);
		std::vector<BoxPart> parts = {{{0.12f * L, 0.08f * L, 0.40f * L}, {0, 0, 0}, 100.0f},
									  {{0.15f * L, 0.10f * L, 0.06f * L}, {0, 0, -0.44f * L}, 100.0f}};
		ships.push_back({world.createCompound(st, parts, 0, 0, false), L, 0.5f * L});
	}

	Result res;
	double t0 = NowMs();
	cat.buildInitialIndex(0.0);
	res.initialBuildMs = NowMs() - t0;

	const int ticks = (int)std::lround(o.seconds / kDt);
	std::vector<double> stepMs;
	double catSum = 0;
	std::vector<uint32_t> found, toSleep;
	for (int tick = 0; tick < ticks; ++tick) {
		double now = tick * (double)kDt;
		double c0 = NowMs();
		cat.update(now);
		double c1 = NowMs();
		res.swapWaitMaxMs = std::max(res.swapWaitMaxMs, c1 - c0);
		if (tick % kQueryEvery == 0) {
			double horizon = kQueryEvery * kDt + 0.5;  // until the next query, plus margin
			found.clear();
			std::vector<Vec3> shipPos;
			for (const Ship& s : ships) {
				BodyState st = world.state(s.body);
				shipPos.push_back(st.globalPosition);
				double r = s.radius + kWakeMargin;
				AABB box;
				const double p[3] = {st.globalPosition.x, st.globalPosition.y, st.globalPosition.z};
				const double v[3] = {st.linearVelocity.x, st.linearVelocity.y, st.linearVelocity.z};
				for (int k = 0; k < 3; ++k) {
					double a = p[k], b = p[k] + v[k] * horizon;
					box.lo[k] = std::min(a, b) - r;
					box.hi[k] = std::max(a, b) + r;
				}
				cat.queryCold(box, now, now + horizon, found);
			}
			std::sort(found.begin(), found.end());
			found.erase(std::unique(found.begin(), found.end()), found.end());
			for (uint32_t id : found) cat.wake(id, world, now);

			toSleep.clear();
			for (uint32_t id : cat.awakeIds()) {
				Vec3 dp = world.centerState(cat.bodyOf(id)).globalPosition;
				bool clear = true;
				for (size_t i = 0; i < ships.size() && clear; ++i) {
					double dx = dp.x - shipPos[i].x, dy = dp.y - shipPos[i].y, dz = dp.z - shipPos[i].z;
					double lim = ships[i].radius + kSleepMargin;
					clear = dx * dx + dy * dy + dz * dz > lim * lim;
				}
				if (clear) toSleep.push_back(id);
			}
			for (uint32_t id : toSleep) cat.sleep(id, world, now);
		}
		double c2 = NowMs();
		catSum += (c2 - c0);
		res.catalogueMax = std::max(res.catalogueMax, c2 - c0);
		res.peakAwake = std::max(res.peakAwake, (int)cat.awakeIds().size());

		double s0 = NowMs();
		world.step(kDt, kSubSteps);
		stepMs.push_back(NowMs() - s0);

		// Audit every second: no cold piece may be inside a ship's contact range.
		if (tick % 30 == 29) {
			double tNext = (tick + 1) * (double)kDt;
			res.audits++;
			for (const Ship& s : ships) {
				Vec3 sp = world.state(s.body).globalPosition;
				for (uint32_t id = 0; id < (uint32_t)o.pieces; ++id) {
					const DebrisRecord& r = cat.record(id);
					if (r.flags & DebrisRecord::kAwake) continue;
					Vec3 p = cat.positionAt(id, tNext);
					double dx = p.x - sp.x, dy = p.y - sp.y, dz = p.z - sp.z, lim = s.radius + r.radius;
					if (dx * dx + dy * dy + dz * dz < lim * lim) res.missed++;
				}
			}
		}
	}
	double end = ticks * (double)kDt;
	// Write every awake piece back so the catalogue is complete, then check round trips.
	std::vector<uint32_t> rest = cat.awakeIds();
	for (uint32_t id : rest) cat.sleep(id, world, end);
	for (int i = 0; i < o.pieces; ++i) {
		const DebrisRecord& r = cat.record(i);
		if (r.flags & DebrisRecord::kTouched) {
			res.touched++;
			continue;
		}
		if (r.t0 == 0) continue;  // never woken
		res.roundtripChecked++;
		const DebrisRecord& a = original[i];
		bool near = std::fabs(r.x0[0]) < 4000 && std::fabs(r.x0[1]) < 4000 && std::fabs(r.x0[2]) < 4000;
		if (near) res.roundtripNear++;
		for (int k = 0; k < 3; ++k) {
			double exact = a.x0[k] + a.v[k] * end;
			double got = r.x0[k] + r.v[k] * (end - r.t0);
			res.roundtripMaxErr = std::max(res.roundtripMaxErr, std::fabs(exact - got));
			if (near) res.roundtripNearErr = std::max(res.roundtripNearErr, std::fabs(exact - got));
		}
	}

	std::sort(stepMs.begin(), stepMs.end());
	double ss = 0;
	for (double v : stepMs) ss += v;
	res.stepAvg = ss / stepMs.size();
	res.stepP95 = stepMs[(size_t)(0.95 * (stepMs.size() - 1))];
	res.stepMax = stepMs.back();
	res.catalogueAvg = catSum / ticks;
	CatalogueStats cs = cat.stats();
	res.wakes = cs.wakes;
	res.sleeps = cs.sleeps;
	res.indexBuilds = cs.indexBuilds;
	res.indexEntries = cs.indexEntries;
	res.memory = cat.memoryBytes();
	res.catalogueHash = cat.hash();
	res.worldHash = world.stateHash();
	for (b3HullData* h : shapes) b3DestroyHull(h);
	return res;
}

}  // namespace

int main(int argc, char** argv) {
	Options o;
	for (int i = 1; i < argc; ++i) {
		auto arg = [&](const char* n) { return std::strcmp(argv[i], n) == 0 && i + 1 < argc; };
		if (arg("--pieces")) o.pieces = std::atoi(argv[++i]);
		else if (arg("--ships")) o.ships = std::atoi(argv[++i]);
		else if (arg("--seconds")) o.seconds = std::atof(argv[++i]);
		else if (arg("--workers")) o.workers = std::atoi(argv[++i]);
		else if (std::strcmp(argv[i], "--quick") == 0) o.quick = true;
		else if (std::strcmp(argv[i], "--no-determinism") == 0) o.determinism = false;
		else {
			std::fprintf(stderr, "unknown argument %s\n", argv[i]);
			return 2;
		}
	}
	if (o.quick) {
		o.pieces = 100000;
		o.seconds = 40;
	}
	std::printf("debris spike  pieces=%d  ships=%d  seconds=%.0f  workers=%d  record=%zu bytes\n", o.pieces, o.ships,
				o.seconds, o.workers, sizeof(DebrisRecord));
	Result r = Run(o);
	std::printf("index      initial build %.0f ms, %d builds, %zu entries, catalogue memory %.1f MB\n", r.initialBuildMs,
				r.indexBuilds, r.indexEntries, r.memory / 1048576.0);
	std::printf("cost       catalogue avg %.3f ms/tick (max %.2f, grid swap wait max %.2f)  |  Box3D step avg %.2f ms, p95 %.2f, max %.2f\n",
				r.catalogueAvg, r.catalogueMax, r.swapWaitMaxMs, r.stepAvg, r.stepP95, r.stepMax);
	std::printf("activity   peak awake %d, wakes %ld, sleeps %ld, pieces hit by ships %d\n", r.peakAwake, r.wakes, r.sleeps,
				r.touched);
	std::printf("missed     %ld cold pieces inside a ship's contact range over %ld audits -> %s\n", r.missed, r.audits,
				r.missed == 0 ? "PASS" : "FAIL");
	std::printf("roundtrip  %d pieces woken and slept untouched, max drift from original line %.6f m; "
				"%d of them slept within 4 km of the world origin: max drift %.6f m\n",
				r.roundtripChecked, r.roundtripMaxErr, r.roundtripNear, r.roundtripNearErr);
	if (o.determinism) {
		Result b = Run(o);
		bool same = r.catalogueHash == b.catalogueHash && r.worldHash == b.worldHash;
		std::printf("determinism catalogue %016" PRIx64 " / %016" PRIx64 ", world %016" PRIx64 " / %016" PRIx64 " -> %s\n",
					r.catalogueHash, b.catalogueHash, r.worldHash, b.worldHash, same ? "IDENTICAL" : "MISMATCH");
	}
	return 0;
}
