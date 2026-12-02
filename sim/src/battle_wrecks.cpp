// Wrecks (docs/wrecks.md): what happens to a ship when it is put out of action.
//
// A ship whose structure reaches zero, or whose crew is all dead, is disabled but holds together:
// a derelict. It stays a physics body and drifts, keeps its module damage, cargo and surviving
// crew, takes hits and collisions, and can be salvaged (and later repaired, recrewed, towed in,
// refurbished or recycled). Only overkill breaks a ship up into debris: structure driven down to
// -kWreckIntegrity of its maximum, by the killing blow or by more damage to the derelict.
// Fighters are too small to leave a hull worth keeping and always break up.
//
// Crew: each crewed hull has a complement. Structure damage kills crew in proportion (most of a
// crew is still alive when the hull is disabled); survivors on a derelict die off slowly, since
// nothing aboard has power; everyone still aboard dies when the hull breaks up.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

namespace {
// Share of the complement killed by structure damage equal to the ship's whole structure.
constexpr float kCrewLossPerStructure = 0.6f;
// Survivors aboard a derelict: half are lost every this many seconds (no power, no life support).
constexpr double kSurvivorHalfLife = 600.0;
}  // namespace

bool Battle::breaksUp(int i) const {
	const Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	if (def.role == "fighter") return true;
	return s.sys.structure <= -kWreckIntegrity * def.structureHP;
}

void Battle::settleKills() {
	for (size_t k = 0; k < killed_.size(); ++k) {
		const int i = killed_[k];
		Ship& s = ships_[i];
		if (s.broken) continue;
		if (breaksUp(i))
			breakUp(i);
		else if (!s.derelict)
			makeDerelict(i);
	}
	killed_.clear();
}

void Battle::makeDerelict(int i) {
	Ship& s = ships_[i];
	const HullDef& def = hulls_[s.hull];
	// What was in its holds and depots stays aboard, as part of the hull's salvage.
	const double tonnes = def.mass / 1000.0;
	Salvage v{kNoDebris, i, (long long)(tonnes * kSalvageMetalShare) + s.cargo[kMetal] + s.pool[kMetal],
			  (long long)(tonnes * kSalvageGasShare) + s.cargo[kGas] + s.pool[kGas]};
	for (int r = 0; r < kResourceCount; ++r) s.cargo[r] = s.pool[r] = 0;
	updateMass(i);
	s.salvage = (int)salvage_.size();
	salvage_.push_back(v);

	s.wrecked = true;
	s.derelict = true;
	s.sys.destroyed = true;  // disabled, whatever is left of the structure
	s.sys.Update(def);
	s.cruise = Cruise::Off;  // a spooling drive dies with the ship
	s.hasTarget = false;
	s.path.clear();
	s.leg = 0;
	s.playerOrder = false;
	s.ramTarget = s.playerAim = s.scriptAim = s.aim = -1;
	s.task = EconTask::None;
	s.dock = -1;
	s.throttle = 0;
	totals_.shipsDestroyed++;
	totals_.derelicts++;
	events_.push_back(BattleEvent{BattleEvent::Destroyed, world_->centerState(s.body).globalPosition, def.length, i});
}

void Battle::crewPass() {
	for (int i = 0; i < (int)ships_.size(); ++i) {
		Ship& s = ships_[i];
		if (s.broken) continue;
		const HullDef& def = hulls_[s.hull];
		const float drop = s.lastStructure - s.sys.structure;
		s.lastStructure = s.sys.structure;
		if (def.crew <= 0) continue;
		if (drop > 0 && s.crew > 0) {
			s.crewLoss += (float)def.crew * kCrewLossPerStructure * drop / def.structureHP;
			int dead = std::min(s.crew, (int)s.crewLoss);
			s.crewLoss -= (float)dead;
			s.crew -= dead;
			totals_.crewLost += dead;
		}
		if (s.crew == 0 && !s.wrecked) killed_.push_back(i);  // nobody left to fly it
	}
	if (!killed_.empty()) settleKills();
}

void Battle::survivorPass() {
	const float share = (float)(1.0 - std::exp2(-(double)kEconEvery * kDt / kSurvivorHalfLife));
	for (int i = 0; i < (int)ships_.size(); ++i) {
		Ship& s = ships_[i];
		if (!s.derelict) continue;
		if (s.crew > 0) {
			s.crewLoss += (float)s.crew * share;
			int dead = std::min(s.crew, (int)s.crewLoss);
			s.crewLoss -= (float)dead;
			s.crew -= dead;
			totals_.crewLost += dead;
		}
		// Stripped bare by salvage: nothing is left holding it together.
		if (s.salvage >= 0 && salvage_[s.salvage].metal <= 0) {
			s.sys.structure = -kWreckIntegrity * hulls_[s.hull].structureHP;
			killed_.push_back(i);
		}
	}
	if (!killed_.empty()) settleKills();
}

}  // namespace usg
