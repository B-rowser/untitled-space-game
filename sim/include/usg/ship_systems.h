// Live ship systems: module HP, power rationing, what the ship can still do, and hit resolution.
//
// Modules are not physics bodies. A hit is resolved by walking the shot's ray through the
// hull's module boxes in hull space: face armour first, then each module it reaches in order,
// with internal structure soaking up penetration along the way. No physics calls in here, so
// it is cheap and easy to test.
#pragma once

#include <array>
#include <vector>

#include "usg/ship_design.h"

namespace usg {

enum class ModuleState : uint8_t { Ok, Degraded, Destroyed, Unpowered };

struct Shot {
	float damage;       // HP
	float penetration;  // mm
	WeaponKind kind = WeaponKind::Cannon;
};

struct HitReport {
	bool hitHull = false;       // ray touched the hull at all
	bool penetrated = false;    // got through the face armour
	int face = -1;
	float t = 0;                // distance along the ray to the hull surface, m
	float structureDamage = 0;
	std::vector<int> modules;   // module indices damaged, in order
	std::vector<float> moduleDamage;
	bool shipDestroyed = false; // structure reached zero on this hit: the ship is disabled (a derelict)
	bool shipBrokenUp = false;  // structure reached -kWreckIntegrity of its maximum: it falls apart
};

struct ShipSystems {
	std::vector<float> hp;            // per module
	std::vector<float> powerFraction; // per module, 0..1, set by Update
	std::vector<ModuleState> state;   // per module, set by Update
	float structure = 0;              // below zero on a derelict, down to -kWreckIntegrity * structureHP
	bool destroyed = false;           // structure gone: disabled, a derelict or debris
	bool cold = false;                // running cold: reactor throttled, engines and guns off

	// Capabilities after damage and power, set by Update.
	float powerOutput = 0, powerDraw = 0;
	float thrust = 0;          // N, main engines
	float lateralThrust = 0;   // N, thrusters
	float torque = 0;          // N m, thrusters
	float sensorRange = 0;     // m, best working passive sensor (eye and heat; also listens on EM)
	float radarRange = 0;      // m, best working radar on a frigate-sized hull
	float lidarRange = 0;      // m, best working lidar (a laser mount paints its own target too)
	float gravRange = 0;       // m, best working grav sensor on a frigate at full burn
	float jamRange = 0;        // m, best working jammer
	float uplinkRange = 0;     // m, best working uplink (0: none, the ship cannot join the chain itself)
	bool command = false;      // a working command uplink: can be the fleet's mothership
	int gunsReady = 0;
	float enginePower = 0;     // W actually feeding the main engines (heat when they burn)
	// Economy (docs/economy.md), after damage and power. Tonnes and tonnes a second.
	float holdCapacity = 0;    // working holds: gas and metal together
	float scoopRate = 0, scoopRange = 0;
	float minerRate = 0, minerRange = 0;
	float depotCapacity = 0;   // working depots: each resource
	float depotRate = 0, depotRange = 0;
	float repairRate = 0, repairRange = 0;  // HP a second, m (repair bays)
	// Defences (docs/weapons.md), after damage and power.
	float shieldMax = 0;       // points the working generators hold up
	float shieldRegen = 0;     // points a second
	bool lifeSupport = true;   // false: a crewed ship whose life support is gone
	// Live pools (Reset fills them; the battle drains and refills them).
	float shield = 0;
	std::array<float, kFamilyCount> ammo{};

	void Reset(const HullDef& def);
	// Recompute states, power rationing and capabilities. Call after damage.
	void Update(const HullDef& def);
};

// A disabled ship (structure at or below zero) holds together as a derelict until its structure
// is driven down to minus this share of its maximum; then it breaks up into debris.
constexpr float kWreckIntegrity = 0.5f;

// Take `damage` off the structure. Sets r.shipDestroyed when it crosses zero and r.shipBrokenUp
// when it crosses the break-up floor (both can happen at once: overkill). Does not call Update.
void DamageStructure(const HullDef& def, ShipSystems& sys, float damage, HitReport& r);

// Running cold caps the reactors at this share of their output (thrusters and sensors only).
constexpr float kColdReactorShare = 0.3f;

// Health factor of a module: 1 when healthy, 0.5 when degraded (HP at or below half), 0 when destroyed.
float HealthFactor(float hp, float maxHp);

// Shield absorption (docs/weapons.md): the share of a shot's damage the shield takes, and the
// shield points each HP absorbed costs.
float ShieldShare(WeaponKind k);
float ShieldCost(WeaponKind k);
// Takes what the shield can from `shot` (lowering sys.shield) and returns what reaches the hull.
// A shot the shield stopped completely comes back with zero damage.
Shot AbsorbShield(ShipSystems& sys, const Shot& shot, float* absorbed = nullptr);

// A blast at hull-space point `p` (missile warheads, docs/weapons.md): the structure takes
// `structure`; each module within `radius` of p takes `moduleDamage` x (1 - distance / radius)
// (radius <= 0: every module takes all of it). Armour does not help. Mutates `sys`, calls Update.
HitReport BlastHit(const HullDef& def, ShipSystems& sys, b3Vec3 p, float structure, float moduleDamage, float radius);

// Ray through the hull in hull space. `dir` must be unit length. Mutates `sys` and calls Update.
HitReport ResolveHit(const HullDef& def, ShipSystems& sys, b3Vec3 origin, b3Vec3 dir, const Shot& shot);

// Distance along the ray to the hull surface, or -1 if it misses. `dir` unit length.
float RayHull(const HullDef& def, b3Vec3 origin, b3Vec3 dir, int* face = nullptr);

}  // namespace usg
