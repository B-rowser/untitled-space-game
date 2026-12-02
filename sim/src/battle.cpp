#include "usg/battle.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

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

constexpr int kActivateEvery = 6;           // ticks between debris wake/sleep passes
constexpr double kWakeMargin = 250.0;       // m beyond a ship's radius
constexpr double kSleepMargin = 600.0;      // hysteresis
constexpr float kShapeDensity = 1.0f;       // collision shapes only; real mass comes from the design
constexpr float kReverseShare = 0.5f;       // engines can push backwards at this share of full thrust
constexpr float kSideShare = 0.25f;         // ... and sideways at this share

double NowMs() {
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

Battle::Battle(const Settings& settings, std::vector<HullDef> hulls, const MapDef* map)
	: settings_(settings), hulls_(std::move(hulls)) {
	world_ = std::make_unique<PhysicsWorld>(WorldSettings{{0, 0, 0}, settings.workers, true});

	Rng rng(settings.seed);
	// Fleet mix per side: mostly small craft, one or two of the biggest. Support hulls (economy)
	// are not in the mix; they are placed after it.
	std::vector<int> combat;
	for (int h = 0; h < (int)hulls_.size(); ++h)
		if (!hulls_[h].support()) combat.push_back(h);
	const int nh = (int)combat.size();
	std::vector<int> mix(nh, nh > 0 ? 100 / nh : 0);
	if (nh == 5) mix = {60, 20, 12, 6, 2};
	for (int side = 0; side < 2 && nh > 0; ++side) {
		// Fleet frame: centre and facing from the map, else the two ends of the z axis.
		Vec3 centre{0, 0, (side == 0 ? -0.5 : 0.5) * settings.fleetGap};
		b3Vec3 ahead = {0, 0, side == 0 ? 1.0f : -1.0f};
		if (map) {
			centre = map->spawn[side];
			b3Vec3 f = {(float)map->facing[side].x, (float)map->facing[side].y, (float)map->facing[side].z};
			if (b3Length(f) > 1e-6f) ahead = b3Normalize(f);
		}
		b3Quat facing = b3Dot(ahead, b3Vec3{0, 0, 1}) < -0.9999f ? b3MakeQuatFromAxisAngle(b3Vec3{0, 1, 0}, B3_PI)
																: b3ComputeQuatBetweenUnitVectors(b3Vec3{0, 0, 1}, ahead);
		int placed = 0;
		std::vector<std::pair<b3Vec3, float>> placedAt;  // fleet-frame positions and lengths so far
		for (int c = nh - 1; c >= 0; --c) {
			int n = c == 0 ? settings.shipsPerSide - placed : std::max(1, settings.shipsPerSide * mix[c] / 100);
			const HullDef& def = hulls_[combat[c]];
			for (int i = 0; i < n && placed < settings.shipsPerSide; ++i, ++placed) {
				float L = def.length;
				bool big = L >= 300.0f;
				double spread = 600.0 + 1.5 * L;
				// In the fleet's frame (+z ahead), big ships in a line at the back. Re-roll a spot
				// that would overlap a ship already placed.
				b3Vec3 local{};
				for (int tries = 0; tries < 20; ++tries) {
					local = {(float)(rng.uniform(-spread, spread) + (big ? (i - n / 2.0) * L * 0.8 : 0.0)),
							 (float)rng.uniform(-spread * 0.4, spread * 0.4), (float)-(big ? 600.0 + L : rng.uniform(0, 500))};
					bool clash = false;
					for (const auto& [q, ql] : placedAt)
						clash = clash || b3Length(b3Sub(q, local)) < 0.6f * (L + ql) + 20.0f;
					if (!clash) break;
				}
				placedAt.push_back({local, L});
				b3Vec3 off = b3RotateVector(facing, local);
				BodyState st{};
				st.globalPosition = {centre.x + off.x, centre.y + off.y, centre.z + off.z};
				st.rotation = facing;
				std::vector<BoxPart> parts;
				for (const HullBox& hb : def.boxes) parts.push_back(BoxPart{hb.half, hb.center, kShapeDensity});
				Ship s{};
				s.hull = combat[c];
				s.side = side;
				s.body = world_->createCompound(st, parts, 0.0f, 0.0f, true);
				world_->setMassData(s.body, def.mass, def.centerOfMass, def.inertia);
				s.hasTarget = false;
				s.sys.Reset(def);
				s.cooldown.assign(def.modules.size(), 0.0f);
				s.gunDir.assign(def.modules.size(), b3Vec3{0, 0, 1});  // guns start trained ahead
				for (size_t m = 0; m < def.modules.size(); ++m)  // stagger the first volley
					if (def.modules[m].rate > 0) s.cooldown[m] = (float)rng.uniform(0, 1.0 / def.modules[m].rate);
				ships_.push_back(std::move(s));
			}
		}
		// Support ships: in a line off the fleet's starboard side, beside the big ships.
		const std::pair<const char*, int> support[] = {
			{"harvester", settings.harvesters}, {"transport", settings.transports}, {"drone", settings.drones},
			{"tender", settings.tenders}};
		int row = 0;
		for (const auto& [role, count] : support) {
			int h = -1;
			for (int k = 0; k < (int)hulls_.size() && h < 0; ++k)
				if (hulls_[k].role == role) h = k;
			if (h < 0) continue;
			const HullDef& def = hulls_[h];
			for (int i = 0; i < count; ++i, ++row) {
				b3Vec3 local = {(float)(-3000.0 - 400.0 * (row % 10)), 0.0f, (float)(-1500.0 - 600.0 * (row / 10))};
				b3Vec3 off = b3RotateVector(facing, local);
				BodyState st{};
				st.globalPosition = {centre.x + off.x, centre.y + off.y, centre.z + off.z};
				st.rotation = facing;
				std::vector<BoxPart> parts;
				for (const HullBox& hb : def.boxes) parts.push_back(BoxPart{hb.half, hb.center, kShapeDensity});
				Ship s{};
				s.hull = h;
				s.side = side;
				s.body = world_->createCompound(st, parts, 0.0f, 0.0f, true);
				world_->setMassData(s.body, def.mass, def.centerOfMass, def.inertia);
				s.hasTarget = false;
				s.sys.Reset(def);
				s.cooldown.assign(def.modules.size(), 0.0f);
				s.gunDir.assign(def.modules.size(), b3Vec3{0, 0, 1});
				ships_.push_back(std::move(s));
			}
		}
	}
	for (Ship& s : ships_) {
		s.mass = hulls_[s.hull].mass;
		s.inertia = hulls_[s.hull].inertia;
		s.crew = hulls_[s.hull].crew;
		s.reserve = (int)(hulls_[s.hull].berths * settings_.startReserve);
		s.lastStructure = s.sys.structure;
		s.lock.assign(hulls_[s.hull].modules.size(), 0.0f);
		s.lockTarget.assign(hulls_[s.hull].modules.size(), -1);
	}

	const float radii[] = {0.5f, 0.8f, 1.2f, 1.8f, 2.5f, 3.5f, 5.0f};
	for (float r : radii) debrisShapes_.push_back(b3CreateRock(r));
	debris_ = std::make_unique<DebrisCatalogue>(DebrisCatalogue::Settings{}, debrisShapes_, 2500.0f);
	std::vector<DebrisFieldDef> fields;
	if (map) fields = map->debris;
	else fields.push_back(DebrisFieldDef{Vec3{0, 0, 0}, settings.debrisFieldHalf, settings.debrisPieces});
	for (const DebrisFieldDef& field : fields) {
		const double fc[3] = {field.center.x, field.center.y, field.center.z};
		for (int i = 0; i < field.pieces; ++i) {
			DebrisRecord r{};
			for (int k = 0; k < 3; ++k) r.x0[k] = rng.uniform(-field.half, field.half);
			r.x0[1] *= 0.3;  // a flattened field reads better on screen
			for (int k = 0; k < 3; ++k) r.x0[k] += fc[k];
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
	}
	debris_->buildInitialIndex(0.0);
	if (map) setupMap(*map);

	// Wreck sections: one box shape per hull box of each design, at the hull's average density.
	rockShapes_ = (int)debrisShapes_.size();
	for (float r : radii) shapeHalf_.push_back(b3Vec3{r, r, r});
	for (const HullDef& def : hulls_) {
		float volume = 0;
		for (const HullBox& b : def.boxes) volume += 8.0f * b.half.x * b.half.y * b.half.z;
		std::vector<uint16_t> ids;
		for (const HullBox& b : def.boxes) {
			b3BoxHull box = b3MakeBoxHull(b.half.x, b.half.y, b.half.z);
			b3HullData* h = b3CloneHull(&box.base);
			wreckShapes_.push_back(h);
			ids.push_back(debris_->addShape(h, def.mass / volume));
			shapeHalf_.push_back(b.half);
		}
		sectionShapes_.push_back(ids);
	}
	rng_ = settings.seed ^ 0xc0ffee1234567ull;
	// Starting resources in each side's mothership (the biggest ship with a command uplink).
	for (int side = 0; side < 2; ++side) {
		int best = -1;
		for (int i = 0; i < (int)ships_.size(); ++i)
			if (ships_[i].side == side && ships_[i].sys.command && ships_[i].sys.depotCapacity > 0 &&
				(best < 0 || hulls_[ships_[i].hull].mass > hulls_[ships_[best].hull].mass))
				best = i;
		if (best >= 0 && (settings.startGas > 0 || settings.startMetal > 0)) setPool(best, settings.startGas, settings.startMetal);
	}
	scripts_ = std::make_unique<ScriptHost>(settings.seed ^ 0x5c41b7ull, settings.scriptBudget);
}

Battle::~Battle() {
	debris_.reset();
	world_.reset();
	for (b3HullData* h : debrisShapes_) b3DestroyHull(h);
	for (b3HullData* h : wreckShapes_) b3DestroyHull(h);
}

ShipView Battle::shipView(int ship) const {
	if (ships_[ship].broken) return ships_[ship].last;
	BodyState st = world_->state(ships_[ship].body);
	return ShipView{st.globalPosition, st.rotation, st.linearVelocity};
}

void Battle::orderMove(int ship, const Vec3& target) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	setCourse(ship, target);
	endJob(ship);
	ships_[ship].task = EconTask::None;
	ships_[ship].playerOrder = true;
	ships_[ship].playerAim = -1;
	ships_[ship].ramTarget = -1;
}

void Battle::orderStop(int ship) {
	if (ship < 0 || ship >= (int)ships_.size()) return;
	ships_[ship].hasTarget = false;
	endJob(ship);
	ships_[ship].task = EconTask::None;
	ships_[ship].playerOrder = false;
	ships_[ship].ramTarget = -1;
	ships_[ship].playerAim = -1;
	ships_[ship].path.clear();
}

void Battle::orderAttack(int ship, int target) {
	if (ship < 0 || ship >= (int)ships_.size() || target < 0 || target >= (int)ships_.size() || ship == target) return;
	if (ships_[target].broken || (!ships_[target].derelict && (ships_[target].wrecked || ships_[target].side == ships_[ship].side))) return;
	Ship& s = ships_[ship];
	endJob(ship);
	s.playerAim = target;
	s.task = EconTask::None;
	s.holdFire = false;  // an attack order lifts the player's hold fire
	s.ramTarget = -1;
	s.playerOrder = true;
	s.hasTarget = false;
	s.path.clear();
}

FireResult Battle::fire(const Vec3& origin, b3Vec3 dir, const Shot& shot) {
	FireResult best;
	float bestT = INFINITY;
	for (int i = 0; i < (int)ships_.size(); ++i) {
		if (ships_[i].broken || ships_[i].cruise == Cruise::Cruising) continue;
		BodyState st = world_->state(ships_[i].body);
		b3Vec3 rel = {(float)(origin.x - st.globalPosition.x), (float)(origin.y - st.globalPosition.y),
					  (float)(origin.z - st.globalPosition.z)};
		b3Vec3 lo = b3InvRotateVector(st.rotation, rel), ld = b3InvRotateVector(st.rotation, dir);
		float t = RayHull(hulls_[ships_[i].hull], lo, ld);
		if (t >= 0 && t < bestT) {
			bestT = t;
			best.ship = i;
		}
	}
	if (best.ship >= 0) {
		Ship& s = ships_[best.ship];
		BodyState st = world_->state(s.body);
		b3Vec3 rel = {(float)(origin.x - st.globalPosition.x), (float)(origin.y - st.globalPosition.y),
					  (float)(origin.z - st.globalPosition.z)};
		best.hit = ResolveHit(hulls_[s.hull], s.sys, b3InvRotateVector(st.rotation, rel), b3InvRotateVector(st.rotation, dir), shot);
		if (best.hit.shipDestroyed || best.hit.shipBrokenUp) {
			killed_.push_back(best.ship);
			settleKills();
		}
	}
	return best;
}

// Autopilot: accelerate toward the target, brake to arrive, turn the nose toward travel.
// What the ship can do comes from its live systems: lose engines and it drifts, lose
// thrusters and it cannot turn, lose the reactor and nothing works.
void Battle::steer(Ship& s) {
	const HullDef& def = hulls_[s.hull];
	const ShipSystems& sys = s.sys;
	if (sys.destroyed || s.wrecked) return;
	BodyState st = steerState_[&s - ships_.data()];
	const float mass = s.mass + (s.towing >= 0 ? ships_[s.towing].mass : 0.0f);  // with cargo and anything in tow
	const float aMain = sys.thrust / mass, aLat = sys.lateralThrust / mass;
	const float aFwd = aMain + aLat, aBack = kReverseShare * aMain + aLat, aSide = kSideShare * aMain + aLat;

	const int self = (int)(&s - ships_.data());
	if (s.playerAim >= 0) attackCourse(self, st);
	if (cruise(self, st)) return;  // the cruise drive has it
	b3Vec3 fwd = b3RotateVector(st.rotation, b3Vec3{0, 0, 1});
	b3Vec3 desiredV = {0, 0, 0};
	b3Vec3 faceDir = fwd;
	if (s.ramTarget >= 0 && !ramAim(self, st, desiredV, faceDir)) {
		s.ramTarget = -1;  // target gone or lost: fall back to whatever else the ship was doing
		if (!s.hasTarget) s.playerOrder = false;
	}
	if (s.ramTarget >= 0) {
		// ramAim set the velocity and facing: full speed, no braking.
	} else if (s.hasTarget) {
		// Fly to the current waypoint; brake only for what is left of the whole path.
		const Vec3& aim = aimPoint(s);
		b3Vec3 to = {(float)(aim.x - st.globalPosition.x), (float)(aim.y - st.globalPosition.y),
					 (float)(aim.z - st.globalPosition.z)};
		float wdist = b3Length(to);
		if (!finalLeg(s) && wdist < std::max(2.0f * def.length, 500.0f)) ++s.leg;  // waypoint reached
		float dist = (float)pathLeft(s, st.globalPosition);
		if (wdist > 1.0f) {
			b3Vec3 dir = b3MulSV(1.0f / wdist, to);
			float brake = std::sqrt(2.0f * aBack * 0.8f * dist);  // speed we can still stop from
			desiredV = b3MulSV(std::min(def.cruiseSpeed, brake), dir);
			if (dist > def.length) faceDir = dir;
		}
		if (s.playerOrder && s.playerAim < 0 && s.task == EconTask::None && dist < std::max(def.length, 30.0f) && b3Length(st.linearVelocity) < 0.1f * def.cruiseSpeed)
			s.playerOrder = false;  // arrived: the script takes over again
	} else if (sys.cold) {
		desiredV = st.linearVelocity;  // running cold with nowhere to go: drift, do not brake
	}
	b3Vec3 jink{0, 0, 0};
	s.evading = s.ramTarget < 0 && s.evade && evasion(self, st, jink);
	if (s.evading) desiredV = b3Add(desiredV, jink);
	if (settings_.avoidance) desiredV = avoidance(self, st, desiredV);
	// Linear: ask for the change in velocity, limited per direction in the ship's frame.
	b3Vec3 dv = b3Sub(desiredV, st.linearVelocity);
	b3Vec3 a = b3InvRotateVector(st.rotation, b3MulSV(1.0f / kDt, dv));
	a.z = std::clamp(a.z, -aBack, aFwd);
	float side = std::sqrt(a.x * a.x + a.y * a.y);
	if (side > aSide) {
		a.x *= aSide / side;
		a.y *= aSide / side;
	}
	s.throttle = 0;
	if (b3Length(dv) > 0.01f) {
		world_->applyForce(s.body, b3MulSV(mass, b3RotateVector(st.rotation, a)));
		if (aMain > 0) s.throttle = std::min(1.0f, std::fabs(a.z) / (a.z > 0 ? aFwd : aBack));
	}

	// Angular: turn at the rate we can still stop from, limited by thruster torque.
	b3Vec3 axis = b3Cross(fwd, faceDir);
	float sinA = b3Length(axis), cosA = b3Dot(fwd, faceDir);
	float angle = std::atan2(sinA, cosA);
	b3Vec3 wDesired = {0, 0, 0};
	if (sinA > 1e-5f) {
		float rate = std::sqrt(2.0f * def.turnAccel * s.turnScale * (sys.torque / std::max(def.torque, 1.0f)) * 0.7f * angle);
		wDesired = b3MulSV(std::min(rate, 1.0f) / sinA, axis);
	} else if (cosA < 0) {
		wDesired = b3RotateVector(st.rotation, b3Vec3{0, 0.5f, 0});  // facing exactly away: pick yaw
	}
	b3Vec3 dw = b3InvRotateVector(st.rotation, b3Sub(wDesired, st.angularVelocity));
	const b3Matrix3& I = s.inertia;
	b3Vec3 tl = {I.cx.x * dw.x / 0.25f, I.cy.y * dw.y / 0.25f, I.cz.z * dw.z / 0.25f};
	float tlen = b3Length(tl);
	if (tlen > sys.torque) tl = b3MulSV(sys.torque / tlen, tl);
	if (tlen > 0) world_->applyTorque(s.body, b3RotateVector(st.rotation, tl));
}

void Battle::activateDebris() {
	double now = time();
	double horizon = kActivateEvery * kDt + 0.5;
	scratch_.clear();
	std::vector<Vec3> shipPos(ships_.size());
	for (size_t i = 0; i < ships_.size(); ++i) {
		if (ships_[i].broken) continue;  // derelicts wake debris too
		BodyState st = world_->state(ships_[i].body);
		shipPos[i] = st.globalPosition;
		if (ships_[i].cruise == Cruise::Cruising) continue;  // out of the physics world
		double r = hulls_[ships_[i].hull].length * 0.5 + kWakeMargin;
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
			if (ships_[i].broken) continue;
			double dx = dp.x - shipPos[i].x, dy = dp.y - shipPos[i].y, dz = dp.z - shipPos[i].z;
			double lim = hulls_[ships_[i].hull].length * 0.5 + kSleepMargin;
			clear = dx * dx + dy * dy + dz * dz > lim * lim;
		}
		if (clear) toSleep.push_back(id);
	}
	for (uint32_t id : toSleep) debris_->sleep(id, *world_, now);
}

void Battle::step() {
	double t0 = NowMs();
	events_.clear();
	debris_->update(time());
	if (tick_ % kActivateEvery == 0) activateDebris();
	scriptMessages_.clear();
	if (tick_ % kSenseEvery == 0) sense();
	if (tick_ % kEconEvery == 0) {
		economy();
		survivorPass();
		wreckJobs();
	}
	deliverOrders();
	runScripts();
	steerState_.resize(ships_.size());
	for (size_t i = 0; i < ships_.size(); ++i)
		if (!ships_[i].broken) steerState_[i] = world_->centerState(ships_[i].body);
	for (Ship& s : ships_) steer(s);
	towForces();
	if (settings_.autoFire) fireControl();
	sustain();
	world_->step(kDt, kSubSteps);
	++tick_;
	impacts();
	advanceProjectiles();
	advanceMissiles();
	crewPass();
	lastStepMs_ = NowMs() - t0;
}

void Battle::debrisNear(const AABB& box, std::vector<DebrisView>& out) {
	double now = time();
	auto view = [&](uint32_t id, Vec3 p, b3Quat q) {
		const DebrisRecord& r = debris_->record(id);
		int kind = r.shape >= rockShapes_ ? 2 : r.sourceShip != UINT32_MAX ? 1 : 0;
		b3Vec3 half = kind == 2 ? shapeHalf_[r.shape] : b3Vec3{r.radius, r.radius, r.radius};
		out.push_back(DebrisView{p, q, half, kind, r.sourceShip});
	};
	for (uint32_t id : debris_->awakeIds()) {
		BodyState st = world_->centerState(debris_->bodyOf(id));
		Vec3 p = st.globalPosition;
		if (p.x < box.lo[0] || p.x > box.hi[0] || p.y < box.lo[1] || p.y > box.hi[1] || p.z < box.lo[2] || p.z > box.hi[2])
			continue;
		view(id, p, st.rotation);
	}
	scratch_.clear();
	debris_->queryCold(box, now, now, scratch_);
	for (uint32_t id : scratch_) view(id, debris_->positionAt(id, now), debris_->orientationAt(id, now));
}

uint64_t Battle::stateHash() const {
	uint64_t h = 1469598103934665603ull;
	auto mix = [&h](float f) {
		uint32_t u;
		std::memcpy(&u, &f, 4);
		h = (h ^ u) * 1099511628211ull;
	};
	for (const Ship& s : ships_) {
		mix(s.sys.structure);
		for (float hp : s.sys.hp) mix(hp);
		h = (h ^ (uint64_t)(s.crew * 4 + s.derelict * 2 + s.broken)) * 1099511628211ull;
		h = (h ^ (uint64_t)(s.reserve * 64 + (int)s.job * 8 + (int)s.yardWork * 2 + (s.towing >= 0))) * 1099511628211ull;
		for (int r = 0; r < kResourceCount; ++r) {
			h = (h ^ (uint64_t)s.cargo[r]) * 1099511628211ull;
			h = (h ^ (uint64_t)s.pool[r]) * 1099511628211ull;
		}
	}
	for (const Salvage& v : salvage_) h = (h ^ (uint64_t)(v.metal * 31 + v.gas)) * 1099511628211ull;
	for (const Projectile& p : projectiles_) {
		mix((float)p.pos.x);
		mix((float)p.pos.z);
	}
	for (const Missile& m : missiles_) {
		mix((float)m.pos.x);
		mix((float)m.pos.y);
		mix(m.hp);
	}
	return world_->stateHash() ^ (debris_->hash() * 0x9e3779b97f4a7c15ull) ^ (h * 0xbf58476d1ce4e5b9ull);
}

}  // namespace usg
