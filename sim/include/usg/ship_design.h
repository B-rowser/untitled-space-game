// Ship designs: a hull (collision boxes, structure, face armour) plus modules at real positions.
//
// Designs are data (JSON, one file per hull, see game/data/ships/). Mass, centre of mass,
// inertia, acceleration and turn rate are all derived from the modules, so moving a reactor or
// adding armour changes how the ship flies. Units in the files: metres, tonnes, kN, MW, mm.
// In code everything is SI (kg, N, W) except armour and penetration, which stay in mm.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "box3d/math_functions.h"

namespace usg {

// Economy modules (docs/economy.md): Hold stores collected mass, Scoop gathers gas, Miner gathers
// metal, Depot is a resource pool (motherships and flagships).
// Repair is a repair bay (docs/wrecks.md): `yield` HP a second of structure or module repair, within `range`.
// Jammer (docs/sensors.md): blinds enemy radar, lidar and uplink near the ship while it is on.
// Defence modules (docs/weapons.md): Shield is a shield generator (feeds the ship's shield pool),
// LifeSupport keeps the crew alive (without it a crewed ship takes no new orders).
enum class ModuleType : uint8_t { Reactor, Engine, Thruster, Sensor, Gun, Uplink, Hold, Scoop, Miner, Depot, Repair, Jammer, Shield, LifeSupport, Count };
// What a sensor module does (docs/sensors.md). Passive: eye, heat and EM listening. Radar: active,
// finds hulls at range and is heard far away. Lidar: active, narrow, precise; paints one target.
// Grav: passive, slow and coarse, sees mass and acceleration through rock and cloud.
enum class SensorBand : uint8_t { Passive, Radar, Lidar, Grav };
const char* ModuleTypeName(ModuleType t);

// What a gun module fires (docs/weapons.md). Each kind belongs to one arsenal family.
// Missile: a launcher (guided missiles). Em: an EM defence projector (pulses that kill missiles).
// MassDriver: throws a big, slow slug (a lump of asteroid) that a ship that sees it coming can sidestep.
enum class WeaponKind : uint8_t { Cannon, PointDefence, Railgun, Laser, Plasma, Radiation, Missile, Em, MassDriver, Count };
enum Family : int { kEnergy, kKinetic, kMissile, kFamilyCount };
const char* WeaponKindName(WeaponKind k);
Family WeaponFamily(WeaponKind k);

// Face zones, named by the outward normal in hull space (+z is the bow, +y dorsal, +x port).
enum Face : int { kBow, kStern, kDorsal, kVentral, kPort, kStarboard, kFaceCount };
const char* FaceName(int face);

struct HullBox {
	b3Vec3 half;    // m
	b3Vec3 center;  // m, hull space
};

struct ModuleDef {
	ModuleType type;
	std::string name;
	b3Vec3 half;    // m
	b3Vec3 center;  // m, hull space
	float mass;     // kg
	float hp;
	float armour;   // mm of plating around the module
	float power;    // W: output for a reactor, draw for everything else
	float thrust;   // N: main thrust (engine, along +z) or attitude thrust (thruster)
	float range;    // m: sensor, gun or uplink range
	bool command = false;  // uplink: can be the root of the fleet's uplink chain (a mothership)
	SensorBand band = SensorBand::Passive;  // sensor modules
	int priority;   // power rationing order: lower is fed first
	// Guns (kinetic): one round every 1/rate seconds at full health and power.
	float damage = 0;          // HP per round
	float penetration = 0;     // mm
	float rate = 0;            // rounds per second
	float muzzleVelocity = 0;  // m/s, added to the ship's velocity
	float spread = 0;          // rad, cone half-angle
	float traverse = 0;        // rad/s the mount slews (turret and elevation together); 0: instant
	// Firing arc: the mount bears on anything within `arc` rad of `facing` (unit, hull space). The
	// hull has to turn for the rest. Designs without `arc_deg` bear all round.
	b3Vec3 facing{0, 0, 1};
	float arc = 3.1415927f;
	// Economy: hold capacity (tonnes, gas and metal together) or depot capacity (tonnes of each);
	// scoop and miner gathering rate, or depot transfer rate (tonnes a second). `range` is how far
	// a scoop or miner reaches from the hull, or how close a ship must come to a depot to dock.
	float capacity = 0;
	float yield = 0;
	// Weapons (docs/weapons.md). `ammo`: arsenal units one shot draws from its family's pool.
	WeaponKind kind = WeaponKind::Cannon;
	float ammo = 1;
	float lockTime = 0;  // s, laser: lock-on time against a target that is not crossing the view
	float splash = 0;    // m, plasma: burst radius
	float charge = 0;    // s, railgun: charge-up before each shot, on a target in range and in its sights
	// Missile launcher: `damage` is the warhead, `splash` its blast radius, `muzzleVelocity` the
	// launch kick, `range` how far out it engages. The missile itself:
	float missileAccel = 0;  // m/s², thrust (and the most it can turn with)
	float burn = 0;          // s of fuel
	float missileHp = 0;     // HP point defence has to strip off it
	// Shield generator: `capacity` is the shield points it adds, `regen` points a second.
	float regen = 0;
};

struct HullDef {
	std::string id;        // file stem, e.g. "frigate"
	std::string name;      // display name
	std::string role;      // fighter, corvette, frigate, cruiser, capital
	float length;          // m, overall
	float cruiseSpeed;     // m/s, autopilot speed limit
	float structureHP;
	float structureDensity;            // kg/m^3 of hull box volume (frame, plating, crew space)
	float internalShielding;           // mm of penetration lost per metre travelled inside the hull
	int crew = 0;                      // full complement (docs/wrecks.md); 0: unmanned (drones)
	int berths = 0;                    // crew reserve capacity: spare crew carried for recrewing
	float training = 0;                // new crew a minute added to the reserve
	// Crew g tolerance (docs/flight.md): the acceleration the crew can take indefinitely, in g.
	// Harder burns kill crew. 0: no limit (unmanned). Defaults by role unless the file sets it.
	float gTolerance = 0;
	// Fastest turn the hull's control system allows, rad/s (`max_turn_rate`). Fighters 3, others 1.
	float maxTurnRate = 1;
	std::array<float, kFaceCount> armour;  // mm
	std::vector<HullBox> boxes;
	std::vector<ModuleDef> modules;
	// Ammunition pools per family (energy charge, kinetic rounds, missiles), in ammo units.
	// A negative value means unlimited (designs without an `arsenal` block).
	std::array<float, kFamilyCount> arsenal{-1.0f, -1.0f, -1.0f};
	bool crewed = false;  // has a life support module: loses new orders when it is gone
	float radarCrossSection = 1;  // radar return relative to a plain hull of this size (shaping, coatings)
	// Support hulls (harvester, transport, drone) are not part of the combat fleet mix.
	bool support() const { return role == "harvester" || role == "transport" || role == "drone" || role == "tender"; }

	// Derived by FinishHullDef().
	float mass = 0;          // kg
	b3Vec3 centerOfMass{};   // hull space
	b3Matrix3 inertia{};     // about the centre of mass, hull axes
	float powerOutput = 0;   // W, all reactors intact
	float powerDraw = 0;     // W, all consumers intact
	float accel = 0;         // m/s^2 forward, all engines intact and powered
	float turnAccel = 0;     // rad/s^2 about the weakest axis, all thrusters intact and powered
	float torque = 0;        // N m, all thrusters
	float lateralThrust = 0; // N, all thrusters (sideways and reverse translation)
	float fightRange = 0;    // m: at least 60% of the aimed firepower (no missiles or point defence) reaches this far
};

// Guns the ship aims at other ships: not launchers, EM projectors or point defence.
inline bool AimedGun(const ModuleDef& m) {
	return m.type == ModuleType::Gun && m.kind != WeaponKind::Missile && m.kind != WeaponKind::Em && m.kind != WeaponKind::PointDefence;
}

// Attitude thrusters fire in opposing pairs to turn; only this share of their thrust is
// available to push the ship sideways or backwards.
constexpr float kThrusterTranslationShare = 0.03f;

// Parses one design. Returns false and fills `error` on bad input. Calls FinishHullDef.
bool ParseHullDef(const std::string& json, const std::string& id, HullDef& out, std::string& error);

// Computes the derived fields from boxes and modules.
void FinishHullDef(HullDef& def);

}  // namespace usg
