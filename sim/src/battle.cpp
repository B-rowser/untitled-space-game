#include "usg/battle.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace usg {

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

constexpr float kHullDensity = 100.0f;      // kg/m^3 averaged over a mostly hollow hull
constexpr int kActivateEvery = 6;           // ticks between debris wake/sleep passes
constexpr double kWakeMargin = 250.0;       // m beyond a ship's radius
constexpr double kSleepMargin = 600.0;      // hysteresis

// Placeholder hull: the same five boxes the M0 spike used. Step 2 replaces this with module data.
std::vector<BoxPart> HullParts(float L) {
	return {
		{{0.12f * L, 0.08f * L, 0.40f * L}, {0, 0, 0}, kHullDensity},
		{{0.15f * L, 0.10f * L, 0.06f * L}, {0, 0, -0.44f * L}, kHullDensity},
		{{0.04f * L, 0.05f * L, 0.08f * L}, {0, 0.13f * L, 0.05f * L}, kHullDensity},
		{{0.03f * L, 0.03f * L, 0.20f * L}, {0.17f * L, 0, 0}, kHullDensity},
		{{0.03f * L, 0.03f * L, 0.20f * L}, {-0.17f * L, 0, 0}, kHullDensity},
	};
}

double NowMs() {
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

Battle::Battle(const Settings& settings) : settings_(settings) {
	classes_ = {
		{"fighter", 12.0f, 60.0f, 220.0f},
		{"corvette", 40.0f, 25.0f, 120.0f},
		{"frigate", 120.0f, 10.0f, 70.0f},
		{"cruiser", 450.0f, 3.0f, 40.0f},
		{"capital", 1500.0f, 1.0f, 25.0f},
	};
	world_ = std::make_unique<PhysicsWorld>(WorldSettings{{0, 0, 0}, settings.workers, true});

	Rng rng(settings.seed);
	// Fleet mix per side: mostly small craft, one capital.
	const int mix[] = {60, 20, 12, 6, 2};  // percent-ish weights
	for (int side = 0; side < 2; ++side) {
		double z0 = side == 0 ? -3500.0 : 3500.0;
		b3Quat facing = side == 0 ? b3Quat_identity : b3MakeQuatFromAxisAngle(b3Vec3{0, 1, 0}, B3_PI);
		int placed = 0;
		for (int c = 4; c >= 0; --c) {
			int n = c == 0 ? settings.shipsPerSide - placed : std::max(1, settings.shipsPerSide * mix[c] / 100);
			for (int i = 0; i < n && placed < settings.shipsPerSide; ++i, ++placed) {
				float L = classes_[c].length;
				double spread = 600.0 + 1.5 * L;
				BodyState st{};
				st.globalPosition = {rng.uniform(-spread, spread) + (c >= 3 ? (i - n / 2.0) * L * 0.8 : 0.0),
									 rng.uniform(-spread * 0.4, spread * 0.4),
									 z0 + (side == 0 ? -1.0 : 1.0) * (c >= 3 ? 600.0 + L : rng.uniform(0, 500))};
				st.rotation = facing;
				Ship s{};
				s.cls = c;
				s.side = side;
				s.body = world_->createCompound(st, HullParts(L), 0.0f, 0.0f, true);
				s.mass = world_->mass(s.body);
				s.inertia = world_->rotationalInertiaDiagonal(s.body);
				s.hasTarget = false;
				ships_.push_back(s);
			}
		}
	}

	const float radii[] = {0.5f, 0.8f, 1.2f, 1.8f, 2.5f, 3.5f, 5.0f};
	for (float r : radii) debrisShapes_.push_back(b3CreateRock(r));
	debris_ = std::make_unique<DebrisCatalogue>(DebrisCatalogue::Settings{}, debrisShapes_, 2500.0f);
	for (int i = 0; i < settings.debrisPieces; ++i) {
		DebrisRecord r{};
		for (int k = 0; k < 3; ++k) r.x0[k] = rng.uniform(-settings.debrisFieldHalf, settings.debrisFieldHalf);
		r.x0[1] *= 0.3;  // a flattened field reads better on screen
		double sp = rng.uniform(0.5, 12.0);
		double u = rng.uniform(-1, 1), th = rng.uniform(0, 2 * B3_PI), q = std::sqrt(1 - u * u);
		r.v[0] = (float)(sp * q * std::cos(th));
		r.v[1] = (float)(sp * u * 0.3);
		r.v[2] = (float)(sp * q * std::sin(th));
		r.q0[3] = 1.0f;
		for (int k = 0; k < 3; ++k) r.w[k] = (float)rng.uniform(-0.4, 0.4);
		r.shape = (uint16_t)(rng.next() % 7);
		r.radius = radii[r.shape];
		r.sourceShip = UINT32_MAX;  // primordial field, not from a ship
		debris_->add(r);
	}
	debris_->buildInitialIndex(0.0);
}

Battle::~Battle() {
	debris_.reset();
	world_.reset();
	for (b3HullData* h : debrisShapes_) b3DestroyHull(h);
}

ShipView Battle::shipView(int ship) const {
	BodyState st = world_->state(ships_[ship].body);
	return ShipView{st.globalPosition, st.rotation, st.linearVelocity};
}

void Battle::orderMove(int ship, const Vec3& target) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	ships_[ship].hasTarget = true;
	ships_[ship].target = target;
}

void Battle::orderStop(int ship) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	ships_[ship].hasTarget = false;
}

// Autopilot: accelerate toward the target, brake to arrive, turn the nose toward travel.
void Battle::steer(Ship& s) {
	const HullClass& c = classes_[s.cls];
	BodyState st = world_->state(s.body);
	b3Vec3 desiredV = {0, 0, 0};
	b3Vec3 faceDir = b3RotateVector(st.rotation, b3Vec3{0, 0, 1});
	if (s.hasTarget) {
		b3Vec3 to = {(float)(s.target.x - st.globalPosition.x), (float)(s.target.y - st.globalPosition.y),
					 (float)(s.target.z - st.globalPosition.z)};
		float dist = b3Length(to);
		if (dist > 1.0f) {
			b3Vec3 dir = b3MulSV(1.0f / dist, to);
			float brake = std::sqrt(2.0f * c.accel * 0.8f * dist);  // speed we can still stop from
			desiredV = b3MulSV(std::min(c.maxSpeed, brake), dir);
			if (dist > c.length) faceDir = dir;
		}
	}
	b3Vec3 dv = b3Sub(desiredV, st.linearVelocity);
	float dvLen = b3Length(dv);
	if (dvLen > 0.01f) {
		float a = std::min(c.accel, dvLen / kDt);
		world_->applyForce(s.body, b3MulSV(s.mass * a / dvLen, dv));
	}
	b3Vec3 fwd = b3RotateVector(st.rotation, b3Vec3{0, 0, 1});
	b3Vec3 err = b3Cross(fwd, faceDir);
	b3Vec3 w = st.angularVelocity;
	world_->applyTorque(s.body, b3Vec3{s.inertia.x * (2.0f * err.x - 2.5f * w.x), s.inertia.y * (2.0f * err.y - 2.5f * w.y),
									   s.inertia.z * (2.0f * err.z - 2.5f * w.z)});
}

void Battle::activateDebris() {
	double now = time();
	double horizon = kActivateEvery * kDt + 0.5;
	scratch_.clear();
	std::vector<Vec3> shipPos(ships_.size());
	for (size_t i = 0; i < ships_.size(); ++i) {
		BodyState st = world_->state(ships_[i].body);
		shipPos[i] = st.globalPosition;
		double r = classes_[ships_[i].cls].length * 0.5 + kWakeMargin;
		const double p[3] = {st.globalPosition.x, st.globalPosition.y, st.globalPosition.z};
		const double v[3] = {st.linearVelocity.x, st.linearVelocity.y, st.linearVelocity.z};
		AABB box;
		for (int k = 0; k < 3; ++k) {
			double a = p[k], b = p[k] + v[k] * horizon;
			box.lo[k] = std::min(a, b) - r;
			box.hi[k] = std::max(a, b) + r;
		}
		debris_->queryCold(box, now, now + horizon, scratch_);
	}
	std::sort(scratch_.begin(), scratch_.end());
	scratch_.erase(std::unique(scratch_.begin(), scratch_.end()), scratch_.end());
	for (uint32_t id : scratch_) debris_->wake(id, *world_, now);

	std::vector<uint32_t> toSleep;
	for (uint32_t id : debris_->awakeIds()) {
		Vec3 dp = world_->centerState(debris_->bodyOf(id)).globalPosition;
		bool clear = true;
		for (size_t i = 0; i < ships_.size() && clear; ++i) {
			double dx = dp.x - shipPos[i].x, dy = dp.y - shipPos[i].y, dz = dp.z - shipPos[i].z;
			double lim = classes_[ships_[i].cls].length * 0.5 + kSleepMargin;
			clear = dx * dx + dy * dy + dz * dz > lim * lim;
		}
		if (clear) toSleep.push_back(id);
	}
	for (uint32_t id : toSleep) debris_->sleep(id, *world_, now);
}

void Battle::step() {
	double t0 = NowMs();
	debris_->update(time());
	if (tick_ % kActivateEvery == 0) activateDebris();
	for (Ship& s : ships_) steer(s);
	world_->step(kDt, kSubSteps);
	++tick_;
	lastStepMs_ = NowMs() - t0;
}

void Battle::debrisNear(const AABB& box, std::vector<Vec3>& positions, std::vector<float>& radii) {
	double now = time();
	for (uint32_t id : debris_->awakeIds()) {
		Vec3 p = world_->centerState(debris_->bodyOf(id)).globalPosition;
		if (p.x < box.lo[0] || p.x > box.hi[0] || p.y < box.lo[1] || p.y > box.hi[1] || p.z < box.lo[2] || p.z > box.hi[2])
			continue;
		positions.push_back(p);
		radii.push_back(debris_->record(id).radius);
	}
	scratch_.clear();
	debris_->queryCold(box, now, now, scratch_);
	for (uint32_t id : scratch_) {
		positions.push_back(debris_->positionAt(id, now));
		radii.push_back(debris_->record(id).radius);
	}
}

uint64_t Battle::stateHash() const {
	return world_->stateHash() ^ (debris_->hash() * 0x9e3779b97f4a7c15ull);
}

}  // namespace usg
