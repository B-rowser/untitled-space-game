// Cruise drive: a torch for crossing a 2000 km map (docs/flight.md).
//
// A move order to a point farther than kCruiseMinDistance spools the drive for kCruiseSpool
// seconds. The ship keeps flying normally while it spools, but its guns are off and it runs hot.
// Then the drive boosts the main engines to kCruiseAccel and the autopilot's top speed to
// kCruiseSpeed. Nothing else changes: the ship stays in the physics world, can be hit and can
// collide, keeps its momentum, and has to flip and burn on the torch to stop. The drive glows on
// thermal sensors far across the map while it burns; coasting with it engaged the ship is warm.
//
// The drive needs working engines and the ship not running cold: losing either (or a stop, a ram
// or a short move) cuts it at once, and the ship coasts on at whatever speed it had. It
// disengages by itself once the ship is near the target and slow enough for its own engines to
// stop in time.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

Vec3 Battle::clampToMap(const Vec3& p) const {
	double r = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
	const double limit = kMapRadius * 0.995;
	if (r <= limit) return p;
	double k = limit / r;
	return Vec3{p.x * k, p.y * k, p.z * k};
}

void Battle::cruise(int i, const BodyState& st) {
	Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	const double now = time();
	const double dist = s.hasTarget ? pathLeft(s, st.globalPosition) : 0.0;
	const float aEngine = s.sys.thrust / std::max(s.mass, 1.0f);
	const bool wanted = settings_.cruiseDrive && s.hasTarget && s.ramTarget < 0 && (s.speedCap <= 0 || s.speedCap > def.cruiseSpeed) &&
						 s.towing < 0;  // no cruising with a tow
	// Able: engines working, not cold, and the torch is actually a boost for this hull.
	const bool able = s.sys.thrust > 0 && !s.sys.cold && !s.sys.destroyed && kCruiseAccel > 1.2 * aEngine;
	const float speed = b3Length(st.linearVelocity);
	s.cruiseV = 0;

	switch (s.cruise) {
		case Cruise::Off:
			if (wanted && able && dist > kCruiseMinDistance) {
				s.cruise = Cruise::Spooling;
				s.cruiseStart = now;
			}
			break;
		case Cruise::Spooling:
			if (!wanted || !able || dist < kCruiseMinDistance * 0.5) s.cruise = Cruise::Off;
			else if (now - s.cruiseStart >= kCruiseSpool) s.cruise = Cruise::Cruising;
			break;
		case Cruise::Cruising: {
			// Close in and slow enough that the ship's own engines (reversed, no flip) can stop it.
			const float ownStop = std::sqrt(2.0f * 0.4f * aEngine * (float)std::max(0.0, dist));
			if (!wanted || !able || (dist < kCruiseMinDistance && speed <= std::max(ownStop, def.cruiseSpeed)))
				s.cruise = Cruise::Off;
			break;
		}
	}
	if (s.cruise == Cruise::Cruising) s.cruiseV = speed;
}

}  // namespace usg
