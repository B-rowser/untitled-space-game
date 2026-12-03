// Newtonian flight: the autopilot (docs/flight.md).
//
// Ships are rigid bodies in zero g with no drag: they keep whatever velocity they have until
// their own engines change it. The autopilot only decides where to point the nose and how hard to
// burn. The main engines are by far the strongest push, so for any big change of velocity it
// turns the nose along the burn: it points at the target to speed up, flips end for end to brake
// ("flip and burn"), and swings sideways to kill drift. Small corrections go on the thrusters and
// on reversed engine thrust without turning.
//
// Speed is limited only by the order: the hull's combat speed for short moves, the cruise drive's
// top speed for long ones, or whatever the order asks. Braking is planned on the same burns: the
// ship plans to stop (or to make the next corner of its path) using 80% of its thrust, counting
// the time a flip takes. Everything is driven by the live systems: lose engines and the ship
// coasts on, lose thrusters and it cannot turn, lose the reactor and nothing works.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

namespace {
constexpr float kReverseShare = 0.5f;  // engines can push backwards at this share of full thrust
constexpr float kSideShare = 0.25f;    // ... and sideways at this share
constexpr float kBrakeMargin = 0.8f;   // plan stops and corners on this share of the thrust
constexpr float kTurnShare = 0.7f;     // plan turns on this share of the thrusters' torque
constexpr float kPi = 3.14159265f;

// Seconds to turn through `angle` (rad) from rest to rest at angular acceleration `alpha`.
// The turn rate is capped at `wMax`.
float TurnTime(float angle, float alpha, float wMax) {
	if (alpha <= 1e-6f) return INFINITY;
	if (std::sqrt(alpha * angle) <= wMax) return 2.0f * std::sqrt(angle / alpha);
	return angle / wMax + wMax / alpha;
}

// The highest speed from which a ship coasting for `delay` seconds and then braking at `a` passes
// a point `d` metres ahead at `vEnd` or slower.
float ApproachSpeed(float d, float vEnd, float a, float delay) {
	if (a <= 1e-6f || !std::isfinite(delay)) return vEnd;
	d = std::max(d, 0.0f);
	float at = a * delay;
	return std::max(vEnd, -at + std::sqrt(at * at + vEnd * vEnd + 2.0f * a * d));
}
}  // namespace

float Battle::FlightCaps::stopSpeed(float d) const {
	return std::max(ApproachSpeed(d, 0, kBrakeMargin * aFwd, tFlip), ApproachSpeed(d, 0, kBrakeMargin * aBack, 0));
}

float Battle::flightSpeedCap(const Ship& s) const {
	if (s.speedCap > 0) return std::min(s.speedCap, (float)kMaxSpeed);
	if (s.cruise == Cruise::Cruising) return (float)kCruiseSpeed;
	return hulls_[s.hull].cruiseSpeed;
}

void Battle::steer(Ship& s) {
	const HullDef& def = hulls_[s.hull];
	const ShipSystems& sys = s.sys;
	s.throttle = 0;
	s.rcs = 0;
	s.accelNow = 0;
	if (sys.destroyed || s.wrecked) return;
	const int self = (int)(&s - ships_.data());
	BodyState st = steerState_[self];
	const float mass = s.mass + (s.towing >= 0 ? ships_[s.towing].mass : 0.0f);  // with cargo and anything in tow
	if (s.orbiting < 0 || (s.playerAim >= 0 && s.orbiting != s.playerAim)) {
		if (s.playerAim >= 0) attackCourse(self, st, s.playerAim);
		else if (s.scriptApproach >= 0 && !s.playerOrder) attackCourse(self, st, s.scriptApproach);
		// In range at the end of the run: do not park, circle.
		const int foe = s.playerAim >= 0 ? s.playerAim : s.playerOrder ? -1 : s.scriptApproach;
		if (foe >= 0 && s.hasTarget && !ships_[foe].derelict) {
			Vec3 p;
			b3Vec3 fv;
			if (foeState(self, foe, p, fv)) {
				const b3Vec3 r{(float)(p.x - st.globalPosition.x), (float)(p.y - st.globalPosition.y), (float)(p.z - st.globalPosition.z)};
				const float stand = orbitStandoff(self, foe);
				const bool slow = b3Length(b3Sub(st.linearVelocity, fv)) < 2.0f * def.cruiseSpeed;
				// A fly-past first goes through to the far side and brakes there.
				const bool through = !s.flyPast || b3Dot(r, s.passDir) < 0;
				if (slow && through && b3Length(r) < 1.3f * stand) {
					s.orbiting = foe;
					s.orbitRadius = stand;
					s.hasTarget = false;
					s.path.clear();
				}
			}
		}
	}
	if (s.hiding && !hideCourse(self, st) && !s.hasTarget) s.hiding = false;
	cruise(self, st);

	// What the ship can do right now. The cruise drive boosts the main engines only.
	const float aEngine = sys.thrust / mass, aLat = sys.lateralThrust / mass;
	const float aMain = s.cruise == Cruise::Cruising && aEngine > 0 ? std::max(aEngine, (float)kCruiseAccel) : aEngine;
	// Crew g-limit: the autopilot never plans or burns harder than this (emergency burns raise it).
	const float aCrew = def.gTolerance > 0 && s.crew > 0 ? def.gTolerance * (float)kG * s.gLimit : INFINITY;
	const float aFwd = std::min(aMain + aLat, aCrew), aBack = std::min(kReverseShare * aEngine + aLat, aCrew),
				aSide = std::min(kSideShare * aEngine + aLat, aCrew);
	const float alpha = def.turnAccel * s.turnScale * (sys.torque / std::max(def.torque, 1.0f)) * kTurnShare;
	const float tFlip = TurnTime(kPi, alpha, def.maxTurnRate);
	// Speed from which the ship can still be at `vEnd` after `d` metres: flip and burn on the main
	// engines, or brake on reversed thrust without turning, whichever is better.
	float tBrakeTurn = tFlip;  // time to swing the nose onto the braking burn (less if it is already round)
	auto approach = [&](float d, float vEnd) {
		return std::max(ApproachSpeed(d, vEnd, kBrakeMargin * aFwd, tBrakeTurn), ApproachSpeed(d, vEnd, kBrakeMargin * aBack, 0));
	};

	const b3Vec3 v = st.linearVelocity;
	const float speed = b3Length(v);
	b3Vec3 fwd = b3RotateVector(st.rotation, b3Vec3{0, 0, 1});
	b3Vec3 desiredV = {0, 0, 0};
	b3Vec3 burnV = {0, 0, 0};  // the velocity the whole manoeuvre is heading for (decides the facing)
	b3Vec3 faceDir = fwd;
	b3Vec3 faceFrom = fwd;  // the direction of the hull that should end up along faceDir: the nose, or
	                        // the side that brings the most guns to bear
	bool canVector = true;  // false: the nose is wanted somewhere particular (a ram)
	if (s.ramTarget >= 0 && !ramAim(self, st, desiredV, faceDir)) {
		s.ramTarget = -1;  // target gone or lost: fall back to whatever else the ship was doing
		if (!s.hasTarget) s.playerOrder = false;
	}
	if (s.ramTarget >= 0) {
		// ramAim set the velocity and facing: full speed at the lead point, no braking.
		canVector = false;
		burnV = desiredV;
	} else if (s.orbiting >= 0 && orbitCourse(self, st, aSide, desiredV)) {
		burnV = desiredV;
		s.braking = false;
	} else if (s.hasTarget) {
		// Fly to the current waypoint; brake for what is left of the whole path and for the corner.
		const float rwBase = std::max(2.0f * def.length, 500.0f);
		auto toAim = [&] {
			const Vec3& aim = aimPoint(s);
			return b3Vec3{(float)(aim.x - st.globalPosition.x), (float)(aim.y - st.globalPosition.y), (float)(aim.z - st.globalPosition.z)};
		};
		b3Vec3 to = toAim();
		float wdist = b3Length(to);
		if (!finalLeg(s) && wdist < std::max(rwBase, speed)) {  // waypoint reached (a second out at speed)
			++s.leg;
			to = toAim();
			wdist = b3Length(to);
		}
		float dist = (float)pathLeft(s, st.globalPosition);
		if (wdist > 1.0f) {
			b3Vec3 dir = b3MulSV(1.0f / wdist, to);
			tBrakeTurn = TurnTime(std::acos(std::clamp(-b3Dot(fwd, dir), -1.0f, 1.0f)), alpha, def.maxTurnRate);
			float vWant = std::min(flightSpeedCap(s), approach(dist, 0));
			if (!finalLeg(s)) {
				// Corner: slow enough to swing onto the next leg within about a waypoint radius.
				const Vec3& a = s.path[s.leg];
				const Vec3& b = s.path[s.leg + 1];
				b3Vec3 next = {(float)(b.x - a.x), (float)(b.y - a.y), (float)(b.z - a.z)};
				float nl = b3Length(next);
				float cosT = nl > 1e-3f ? b3Dot(dir, b3MulSV(1.0f / nl, next)) : 1.0f;
				float sinHalf = std::sqrt(std::max(0.0f, 0.5f * (1.0f - cosT)));
				float vCorner = std::max(def.cruiseSpeed, std::sqrt(kBrakeMargin * aFwd * rwBase / std::max(sinHalf, 0.05f)));
				vWant = std::min(vWant, approach(wdist, vCorner));
			}
			desiredV = b3MulSV(vWant, dir);
			// Braking (already at or past the stopping curve, or over the speed cap): the manoeuvre
			// is to shed the speed; otherwise it is to reach the wanted velocity.
			float along = b3Dot(v, dir);
			// (Hysteresis: once braking, keep at it unless well under the curve, or it flips back and forth.)
			const float curve = approach(dist, 0);
			s.braking = s.braking ? along > 0.7f * std::min(curve, flightSpeedCap(s)) : (along > 0.95f * curve || along > 1.05f * flightSpeedCap(s));
			const bool braking = s.braking;
			burnV = braking ? b3MulSV(std::min(vWant, flightSpeedCap(s)) * (finalLeg(s) ? 0.0f : 1.0f), dir) : desiredV;
			// Nose toward the target while speeding up; while braking, leave it where the burn has it
			// (turning it back to the target only to flip again wastes the burn).
			if (dist > def.length && !braking) faceDir = dir;
		}
		if (s.playerOrder && s.playerAim < 0 && !s.hiding && s.task == EconTask::None && dist < std::max(def.length, 30.0f) && speed < 0.1f * def.cruiseSpeed)
			s.playerOrder = false;  // arrived: the script takes over again
	} else if (sys.cold) {
		s.braking = false;
		desiredV = v;  // running cold with nowhere to go: drift, do not brake
		burnV = v;
	}
	b3Vec3 jink{0, 0, 0};
	bool incoming = false;
	s.evading = s.ramTarget < 0 && s.evade && evasion(self, st, jink, incoming);
	if (s.evading) {
		desiredV = b3Add(desiredV, jink);
		burnV = b3Add(burnV, jink);
	}
	if (settings_.avoidance) {
		b3Vec3 avoided = avoidance(self, st, desiredV, FlightCaps{aFwd, aBack, aSide, tFlip});
		// A fast ship may have to brake hard for traffic, so it turns its main engines onto that.
		// At combat speed a dodge is a nudge: thrusters do it, and the ship does not swing round.
		if (b3Length(desiredV) > def.cruiseSpeed) burnV = b3Add(burnV, b3Sub(avoided, desiredV));
		desiredV = avoided;
	}

	// Bring the guns to bear: with an enemy about in gun range, the hull turns whichever side has the
	// most working guns in reach onto it, parked, circling or coasting. Big burns below still win.
	bool gunsOn = false;  // the hull is being held for the guns
	if (canVector && !sys.cold && s.cruise == Cruise::Off && !s.holdFire && !s.hiding && !(s.hasTarget && s.braking)) {
		const int foe = s.playerAim >= 0 ? s.playerAim : s.orbiting >= 0 ? s.orbiting : s.scriptApproach >= 0 ? s.scriptApproach : s.aim;
		Vec3 p;
		b3Vec3 fv;
		if (foe >= 0 && foeState(self, foe, p, fv)) {
			const b3Vec3 at{(float)(p.x - st.globalPosition.x), (float)(p.y - st.globalPosition.y), (float)(p.z - st.globalPosition.z)};
			const float range = b3Length(at);
			float reach = 0;
			for (const ModuleDef& m : def.modules)
				if (AimedGun(m)) reach = std::max(reach, m.range);
			if (range > 1.0f && range < 1.3f * reach) {
				const b3Vec3 u = b3MulSV(1.0f / range, at);
				if ((tick_ + self) % 30 == 0) s.bearing = gunBearing(self, b3InvRotateVector(st.rotation, u), range);
				faceFrom = b3RotateVector(st.rotation, s.bearing);
				faceDir = u;
				gunsOn = !incoming;
			}
		}
	}

	// Facing: turn the main engines onto a big burn when that beats pushing on the weaker
	// reverse and side thrust (flip and burn); keep it there until the burn is nearly done.
	bool mainHeld = false;
	if (canVector) {
		b3Vec3 dvTot = b3Sub(burnV, v);
		float L = b3Length(dvTot);
		bool vector = false;
		if (L > 1e-3f && aFwd > 0) {
			b3Vec3 u = b3MulSV(1.0f / L, dvTot);
			float c = std::clamp(b3Dot(fwd, u), -1.0f, 1.0f);
			float sn = std::sqrt(std::max(0.0f, 1.0f - c * c));
			float ax = c >= 0 ? aFwd : aBack;
			float kx = ax > 0 ? c / ax : INFINITY, ky = aSide > 0 ? sn / aSide : (sn > 1e-4f ? INFINITY : 0.0f);
			float aNow = 1.0f / std::max(std::sqrt(kx * kx + ky * ky), 1e-6f);
			float tNow = L / aNow;
			float tTurn = TurnTime(std::acos(c), alpha, def.maxTurnRate) + L / aFwd;
			vector = s.vectoring ? (L > 0.3f * aFwd && tTurn < 1.5f * tNow) : (L > aFwd && tTurn < 0.7f * tNow);
			// With guns on an enemy, jinks and corrections go on the thrusters: the hull only swings away
			// for a burn beyond combat speed, or to dodge a missile or a slug.
			if (gunsOn && L < def.cruiseSpeed) vector = false;
			if (vector) faceDir = u, faceFrom = fwd;
			// Mid-flip the main engines would push the ship sideways: hold them until the nose is on.
			mainHeld = vector && c < 0.9f;
		}
		s.vectoring = vector;
	} else {
		s.vectoring = false;
	}

	// Linear: ask for the change in velocity, limited per direction in the ship's frame.
	b3Vec3 dv = b3Sub(desiredV, v);
	b3Vec3 a = b3InvRotateVector(st.rotation, b3MulSV(1.0f / kDt, dv));
	a.z = std::clamp(a.z, -aBack, mainHeld ? aLat : aFwd);
	float side = std::sqrt(a.x * a.x + a.y * a.y);
	if (side > aSide) {
		a.x *= aSide / side;
		a.y *= aSide / side;
		side = aSide;
	}
	if (b3Length(a) > aCrew) a = b3MulSV(aCrew / b3Length(a), a);
	if (b3Length(dv) > 0.01f) {
		world_->applyForce(s.body, b3MulSV(mass, b3RotateVector(st.rotation, a)));
		s.accelNow = b3Length(a);
		if (aMain > 0) s.throttle = std::min(1.0f, a.z > 0 ? std::max(0.0f, a.z - aLat) / aMain : -a.z / std::max(aBack, 1e-6f));
		if (aSide > 0) s.rcs = std::min(1.0f, side / aSide);
	}

	// Angular: turn at the rate we can still stop from, limited by thruster torque.
	b3Vec3 axis = b3Cross(faceFrom, faceDir);
	float sinA = b3Length(axis), cosA = b3Dot(faceFrom, faceDir);
	float angle = std::atan2(sinA, cosA);
	b3Vec3 wDesired = {0, 0, 0};
	const float rate = std::min(std::sqrt(2.0f * alpha * angle), def.maxTurnRate);
	if (cosA < 0 && sinA < 0.05f) {
		// Nearly end for end (a flip): the cross product is noise, so turn about the axis already
		// spinning, or else yaw.
		b3Vec3 w = b3MulAdd(st.angularVelocity, -b3Dot(st.angularVelocity, faceFrom), faceFrom);
		b3Vec3 up = b3RotateVector(st.rotation, b3Vec3{0, 1, 0});
		if (std::fabs(b3Dot(up, faceFrom)) > 0.9f) up = fwd;  // turning a deck onto the target: any other axis
		b3Vec3 about = b3Length(w) > 1e-4f ? b3Normalize(w) : up;
		wDesired = b3MulSV(rate, about);
	} else if (sinA > 1e-5f) {
		wDesired = b3MulSV(rate / sinA, axis);
	}
	b3Vec3 dw = b3InvRotateVector(st.rotation, b3Sub(wDesired, st.angularVelocity));
	const b3Matrix3& I = s.inertia;
	b3Vec3 tl = {I.cx.x * dw.x / 0.25f, I.cy.y * dw.y / 0.25f, I.cz.z * dw.z / 0.25f};
	float tlen = b3Length(tl);
	if (tlen > sys.torque) tl = b3MulSV(sys.torque / tlen, tl);
	if (tlen > 0) {
		world_->applyTorque(s.body, b3RotateVector(st.rotation, tl));
		if (sys.torque > 0 && b3Length(dw) > 0.01f) s.rcs = std::max(s.rcs, std::min(1.0f, tlen / sys.torque));
	}
}

}  // namespace usg

namespace usg {

// --- Hiding behind rocks and script attack runs -----------------------------------------------

namespace {
constexpr double kHideMargin = 200.0;  // m between the rock's surface and the hiding ship's hull
}  // namespace

bool Battle::hideCourse(int i, const BodyState& st) {
	Ship& s = ships_[i];
	if (s.hasTarget && (tick_ + i) % 30 != 0) return true;
	// The nearest enemy the ship knows of, where it should be by now.
	const std::vector<Track>& known = knowledge(i);
	const Vec3& at = st.globalPosition;
	auto dist2 = [](const Vec3& a, const Vec3& b) {
		return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z);
	};
	Vec3 enemy{};
	double nearest = INFINITY;
	for (int j = 0; j < (int)known.size() && j < (int)ships_.size(); ++j) {
		const Track& k = known[j];
		if (!k.known || ships_[j].side == s.side || ships_[j].wrecked) continue;
		double age = time() - k.seen;
		Vec3 p{k.pos.x + k.vel.x * age, k.pos.y + k.vel.y * age, k.pos.z + k.vel.z * age};
		double d = dist2(p, at);
		if (d < nearest) nearest = d, enemy = p;
	}
	if (nearest == INFINITY) return false;
	// The closest spot in the shadow of a rock big enough to cover the ship.
	const HullDef& def = hulls_[s.hull];
	double best = INFINITY;
	Vec3 goal{};
	for (const AsteroidDef& rock : nav_.obstacles()) {
		if (rock.radius < 0.5 * def.length) continue;
		double ux = rock.center.x - enemy.x, uy = rock.center.y - enemy.y, uz = rock.center.z - enemy.z;
		double L = std::sqrt(ux * ux + uy * uy + uz * uz);
		if (L <= rock.radius) continue;  // the enemy is at the rock itself
		double stand = (rock.radius + 0.5 * def.length + kHideMargin) / L;
		Vec3 g{rock.center.x + ux * stand, rock.center.y + uy * stand, rock.center.z + uz * stand};
		double d = dist2(g, at);
		if (d < best) best = d, goal = g;
	}
	if (best == INFINITY) return false;
	// Keep the course while the spot moves less than a hull length (no replanning for nothing).
	if (s.hasTarget && dist2(goal, s.target) < (double)def.length * def.length) return true;
	bool keep = s.playerOrder;
	setCourse(i, goal);
	s.playerOrder = keep;
	return true;
}

bool Battle::orderHide(int ship, bool player) {
	if (ship < 0 || ship >= (int)ships_.size()) return false;
	Ship& s = ships_[ship];
	if (s.wrecked || s.broken) return false;
	if (!player && (s.playerOrder || s.hiding)) return s.hiding;  // scripts repeat their orders
	if (player) {
		endJob(ship);
		s.task = EconTask::None;
		s.playerAim = -1;
		s.ramTarget = -1;
	}
	clearCourseOrders(s);
	s.hiding = true;
	s.hasTarget = false;
	s.path.clear();
	if (!hideCourse(ship, world_->centerState(s.body))) {
		s.hiding = false;
		return false;
	}
	if (player) s.playerOrder = true;
	return true;
}

void Battle::scriptApproach(int ship, int target) {
	if (ship < 0 || ship >= (int)ships_.size() || target < 0 || target >= (int)ships_.size() || ship == target) return;
	Ship& s = ships_[ship];
	if (s.playerOrder || s.scriptApproach == target) return;
	clearCourseOrders(s);
	s.scriptApproach = target;
	s.ramTarget = -1;
	s.hasTarget = false;
	s.path.clear();
}

// --- Circling and bringing guns to bear ---------------------------------------------------------

bool Battle::foeState(int i, int foe, Vec3& p, b3Vec3& v) const {
	if (foe < 0 || foe >= (int)ships_.size() || ships_[foe].broken) return false;
	if (ships_[foe].derelict) {  // wrecks are plain to see, and not tracked
		p = steerState_[foe].globalPosition;
		v = steerState_[foe].linearVelocity;
		return true;
	}
	const std::vector<Track>& known = knowledge(i);
	if (ships_[foe].wrecked || ships_[foe].sys.destroyed || foe >= (int)known.size() || !known[foe].known) return false;
	const Track& k = known[foe];
	const double age = time() - k.seen;
	p = Vec3{k.pos.x + k.vel.x * age, k.pos.y + k.vel.y * age, k.pos.z + k.vel.z * age};
	v = k.vel;
	return true;
}

// Circling distance: 70% of the range most of the guns reach, outside the traffic rule's safe distance.
float Battle::orbitStandoff(int i, int target) const {
	const HullDef& def = hulls_[ships_[i].hull];
	return std::max(0.7f * def.fightRange, 0.65f * (hulls_[ships_[target].hull].length + def.length) + 100.0f);
}

void Battle::scriptOrbit(int ship, int target, float radius) {
	if (ship < 0 || ship >= (int)ships_.size() || target < 0 || target >= (int)ships_.size() || ship == target) return;
	Ship& s = ships_[ship];
	if (s.playerOrder || ships_[target].broken) return;
	const float clear = 0.65f * (hulls_[ships_[target].hull].length + hulls_[s.hull].length) + 100.0f;
	const float r = radius > 0 ? std::max(radius, clear) : orbitStandoff(ship, target);
	if (s.orbiting != target) {  // scripts repeat their orders
		clearCourseOrders(s);
		s.orbiting = target;
		s.ramTarget = -1;
		s.hasTarget = false;
		s.path.clear();
	}
	s.orbitRadius = r;
}

// The velocity that carries the ship round its target at orbitRadius, moving with it. Every ship
// has its own tilted circle, so a group surrounds the target in three dimensions rather than
// queueing round one ring. False (and the order dropped) when the target is gone or lost.
bool Battle::orbitCourse(int i, const BodyState& st, float aSide, b3Vec3& desiredV) {
	Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	Vec3 p;
	b3Vec3 fv;
	if (!foeState(i, s.orbiting, p, fv) || ships_[s.orbiting].derelict) {
		if (s.playerAim == s.orbiting) s.playerAim = -1, s.playerOrder = false;  // the attack is over
		s.orbiting = -1;
		return false;
	}
	b3Vec3 r{(float)(st.globalPosition.x - p.x), (float)(st.globalPosition.y - p.y), (float)(st.globalPosition.z - p.z)};
	const float d = b3Length(r), R = std::max(s.orbitRadius, 1.0f);
	if (s.playerAim == s.orbiting && d > 2.0f * R) {  // it got away: close on it again
		s.orbiting = -1;
		return false;
	}
	const b3Vec3 out = d > 1e-3f ? b3MulSV(1.0f / d, r) : b3Vec3{0, 0, 1};
	// Tilt by ship (golden angle): up to 40 degrees off the horizontal plane.
	const float az = 2.3999632f * (float)i, tilt = 0.7f * (float)((i * 7) % 10) / 9.0f;
	b3Vec3 axis{std::sin(tilt) * std::cos(az), std::cos(tilt), std::sin(tilt) * std::sin(az)};
	b3Vec3 round = b3Cross(axis, out);
	if (b3Length(round) < 0.2f) round = b3Cross(b3Vec3{1, 0, 0}, out);  // over the pole
	round = b3MulSV(s.orbitSpin, b3Normalize(round));
	// As fast as the thrusters can bend the path, up to combat speed.
	const float vt = std::min(0.9f * def.cruiseSpeed, std::sqrt(0.5f * std::max(aSide, 0.0f) * R));
	if ((tick_ + i) % 30 == 0 && !nav_.obstacles().empty()) {
		const double room = 0.6 * def.length + 100.0;
		auto ahead = [&](float sign) {
			const float reach = sign * std::min(20.0f * vt, R);
			return Vec3{st.globalPosition.x + round.x * reach, st.globalPosition.y + round.y * reach, st.globalPosition.z + round.z * reach};
		};
		if (!nav_.clear(st.globalPosition, ahead(1), room) && nav_.clear(st.globalPosition, ahead(-1), room)) {
			s.orbitSpin = -s.orbitSpin;
			round = b3Neg(round);
		}
	}
	// Spiral in or out onto the circle, no faster than it can be stopped.
	const float off = R - d;
	const float vr = std::copysign(std::min({std::fabs(off) * 0.2f, std::sqrt(std::max(aSide, 0.0f) * std::fabs(off)), 0.9f * def.cruiseSpeed}), off);
	const float share = std::sqrt(std::max(0.0f, 1.0f - (vr * vr) / (def.cruiseSpeed * def.cruiseSpeed)));
	// Move with the target, but a little slower than it and never faster than combat speed: two ships
	// circling each other would otherwise carry each other off across the map.
	const float fs = b3Length(fv);
	const b3Vec3 with = b3MulSV(0.85f * std::min(1.0f, def.cruiseSpeed / std::max(fs, 1.0f)), fv);
	desiredV = b3Add(with, b3Add(b3MulSV(vt * share, round), b3MulSV(vr, out)));
	return true;
}

// Which way to present the hull: the hull-space direction that, pointed at the target, has the most
// firepower bearing on it from guns that still work and reach. Near-ties go to the bow (thickest
// armour), then to whatever is already closest, so ships do not dither.
b3Vec3 Battle::gunBearing(int i, b3Vec3 toFoe, float range) const {
	const Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	b3Vec3 best{0, 0, 1};
	float bestScore = -1, total = 0;
	std::vector<std::pair<const ModuleDef*, float>> guns;
	for (size_t m = 0; m < def.modules.size(); ++m) {
		const ModuleDef& g = def.modules[m];
		if (!AimedGun(g)) continue;
		const Family fam = WeaponFamily(g.kind);
		if (s.sys.ammo[fam] >= 0 && s.sys.ammo[fam] < g.ammo) continue;
		const float w = s.sys.state[m] == ModuleState::Destroyed || s.sys.hp[m] <= 0 ? 0.0f : s.sys.powerFraction[m] * g.damage * g.rate * (range <= 1.1f * g.range ? 1.0f : 0.1f);
		if (w > 0) guns.push_back({&g, w}), total += w;
	}
	if (guns.empty()) return best;
	// Every 11 degrees of yaw: the angle where a broadside and the bow guns both bear is narrow.
	for (int y = -2; y <= 2; ++y)
		for (int a = 0; a < 32; ++a) {
			if (std::abs(y) == 2 && a > 0) break;  // straight up or down: once
			const float el = 0.7853982f * (float)y, yaw = 0.1963495f * (float)a;
			const b3Vec3 u{std::cos(el) * std::sin(yaw), std::sin(el), std::cos(el) * std::cos(yaw)};
			float score = 0;
			for (const auto& [g, w] : guns)
				if (b3Dot(g->facing, u) >= std::cos(std::max(g->arc - 0.05f, 0.02f)) - 1e-4f) score += w;
			score = score / total + 0.06f * u.z + 0.04f * b3Dot(u, toFoe) + 0.04f * b3Dot(u, s.bearing);
			if (score > bestScore + 1e-5f) bestScore = score, best = u;
		}
	return best;
}

void Battle::setGLimit(int ship, float limit) {
	if (ship >= 0 && ship < (int)ships_.size()) ships_[ship].gLimit = std::clamp(limit, 0.1f, 20.0f);
}

// Crew casualties from acceleration: none up to the tolerance, then a share of the crew a second
// that grows with the square of the excess (kGDeathRate at twice the tolerance, four times that at
// three times it). A crew killed to the last leaves the ship disabled, like any crewless ship.
void Battle::gPass() {
	for (int i = 0; i < (int)ships_.size(); ++i) {
		Ship& s = ships_[i];
		const HullDef& def = hulls_[s.hull];
		if (s.wrecked || s.crew <= 0 || def.gTolerance <= 0) continue;
		const float over = s.accelNow / (float)kG / def.gTolerance - 1.0f;
		if (over <= 0) continue;
		s.gLoss += (float)s.crew * (float)kGDeathRate * over * over * kDt;
		int dead = std::min(s.crew, (int)s.gLoss);
		if (dead <= 0) continue;
		s.gLoss -= (float)dead;
		s.crew -= dead;
		totals_.crewLost += dead;
		totals_.gDeaths += dead;
	}
}

}  // namespace usg
