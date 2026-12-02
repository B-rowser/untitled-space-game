// Cruise drive: how ships cross a 2000 km map.
//
// A move order to a point farther than kCruiseMinDistance spools the drive for kCruiseSpool
// seconds. The ship keeps steering normally, turning toward the target, but its guns are off and
// it runs hot. Then the ship leaves the physics world (its body is disabled) and travels in a
// straight line at up to kCruiseSpeed, braking so it drops out close to the target at its normal
// cruise speed. While cruising it cannot be hit, cannot collide and does not wake debris. Its
// sensors and uplink still work, and its drive glows on thermal sensors far across the map.
//
// The drive needs working engines and the ship not running cold; losing either while spooling
// cancels it. A stop order, a ram order or a new short move drops the ship out at once.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

namespace {
b3Vec3 Sub(const Vec3& a, const Vec3& b) { return b3Vec3{(float)(a.x - b.x), (float)(a.y - b.y), (float)(a.z - b.z)}; }
// `q` turned the shortest way so its nose (+z) points along unit `dir` (roll kept).
b3Quat Facing(b3Quat q, b3Vec3 dir) {
	b3Vec3 fwd = b3RotateVector(q, b3Vec3{0, 0, 1});
	if (b3Dot(fwd, dir) > 0.99999f) return q;
	return b3NormalizeQuat(b3MulQuat(b3ComputeQuatBetweenUnitVectors(fwd, dir), q));
}
}  // namespace

Vec3 Battle::clampToMap(const Vec3& p) const {
	double r = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
	const double limit = kMapRadius * 0.995;
	if (r <= limit) return p;
	double k = limit / r;
	return Vec3{p.x * k, p.y * k, p.z * k};
}

void Battle::dropOut(int i, b3Vec3 velocity) {
	Ship& s = ships_[i];
	if (s.cruise == Cruise::Cruising) {
		BodyState o = world_->state(s.body);
		world_->setEnabled(s.body, true);
		world_->setPose(s.body, o.globalPosition, o.rotation, velocity);
	}
	s.cruise = Cruise::Off;
	s.cruiseV = 0;
}

bool Battle::cruise(int i, const BodyState& st) {
	Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	const double now = time();
	double dist = 0, wdist = 0;  // along the whole path; to the current waypoint
	b3Vec3 dir = {0, 0, 1};
	if (s.hasTarget) {
		b3Vec3 to = Sub(aimPoint(s), st.globalPosition);
		wdist = b3Length(to);
		if (wdist > 1e-3) dir = b3MulSV((float)(1.0 / wdist), to);
		dist = pathLeft(s, st.globalPosition);
	}
	const bool wanted = settings_.cruiseDrive && s.hasTarget && s.ramTarget < 0 && s.towing < 0;  // no cruising with a tow
	const bool able = s.sys.thrust > 0 && !s.sys.cold && !s.sys.destroyed;

	switch (s.cruise) {
		case Cruise::Off:
			if (wanted && able && dist > kCruiseMinDistance) {
				s.cruise = Cruise::Spooling;
				s.cruiseStart = now;
			}
			return false;
		case Cruise::Spooling:
			if (!wanted || !able || dist < kCruiseMinDistance * 0.5) {
				s.cruise = Cruise::Off;
				return false;
			}
			if (now - s.cruiseStart < kCruiseSpool) return false;  // steer normally while spooling
			// Engage: out of the physics world, keeping the speed it has along the course.
			s.cruise = Cruise::Cruising;
			s.cruiseV = std::max(0.0f, b3Dot(st.linearVelocity, dir));
			world_->setEnabled(s.body, false);
			s.throttle = 1;
			break;
		case Cruise::Cruising:
			if (!wanted) {
				dropOut(i, b3MulSV(std::min(s.cruiseV, def.cruiseSpeed), dir));
				return false;
			}
			break;
	}

	// Cruising: straight at the target, as fast as the drive allows while still able to brake to
	// the ship's normal speed by the drop-out point.
	const double dropAt = std::max(2.0 * def.length, 2000.0);
	const double left = dist - dropAt;
	const double vEnd = def.cruiseSpeed;
	double brake = std::sqrt(vEnd * vEnd + 2.0 * kCruiseAccel * std::max(0.0, left));
	double v = std::min({(double)s.cruiseV + kCruiseAccel * kDt, kCruiseSpeed, brake});
	double stepLen = v * kDt;
	if (!finalLeg(s) && wdist <= stepLen) {  // a waypoint around a rock: turn there and go on
		BodyState o = world_->state(s.body);
		b3Vec3 offset = Sub(o.globalPosition, st.globalPosition);
		const Vec3& w = aimPoint(s);
		++s.leg;
		b3Vec3 next = Sub(aimPoint(s), w);
		b3Vec3 ndir = b3Length(next) > 1e-3f ? b3Normalize(next) : dir;
		world_->setPose(s.body, Vec3{w.x + offset.x, w.y + offset.y, w.z + offset.z}, Facing(o.rotation, ndir), b3Vec3{0, 0, 0});
		s.cruiseV = (float)v;
		return true;
	}
	if (left <= stepLen) {  // arrive: drop out at the drop-out point at normal speed
		BodyState o = world_->state(s.body);
		b3Vec3 offset = Sub(o.globalPosition, st.globalPosition);  // body origin vs centre of mass
		Vec3 c{st.globalPosition.x + dir.x * std::max(0.0, left), st.globalPosition.y + dir.y * std::max(0.0, left),
			   st.globalPosition.z + dir.z * std::max(0.0, left)};
		world_->setPose(s.body, Vec3{c.x + offset.x, c.y + offset.y, c.z + offset.z}, Facing(o.rotation, dir), b3Vec3{0, 0, 0});
		s.cruiseV = (float)vEnd;
		dropOut(i, b3MulSV((float)vEnd, dir));
		return true;
	}
	s.cruiseV = (float)v;
	BodyState o = world_->state(s.body);
	world_->setPose(s.body, Vec3{o.globalPosition.x + dir.x * stepLen, o.globalPosition.y + dir.y * stepLen, o.globalPosition.z + dir.z * stepLen},
					Facing(o.rotation, dir), b3Vec3{0, 0, 0});
	return true;
}

}  // namespace usg
