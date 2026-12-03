// Battle: one running simulation, the thing the Godot front end (and headless tests) drive.
//
// Owns the Box3D region world, the ships (designs, live systems and autopilots), and the debris
// catalogue that wakes debris near ships. Everything here is deterministic: the same orders on
// the same ticks give the same state on every machine running the same build.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "usg/debris_catalogue.h"
#include "usg/map_def.h"
#include "usg/navigation.h"
#include "usg/physics_world.h"
#include "usg/scripting.h"
#include "usg/ship_design.h"
#include "usg/ship_systems.h"

namespace usg {

struct ShipView {  // what the front end needs each tick
	Vec3 position;   // hull origin, global metres
	b3Quat rotation;
	b3Vec3 velocity;
};

struct Projectile {  // a kinetic round in flight: straight line, no physics body
	Vec3 pos;
	b3Vec3 vel;
	float damage, penetration;
	WeaponKind kind = WeaponKind::Cannon;
	float splash = 0;  // m, plasma burst radius
	int shooter, side;
	uint64_t expires;  // tick
};

struct Missile {  // a guided missile in flight (battle_missiles.cpp): no physics body
	Vec3 pos;
	b3Vec3 vel;
	int shooter, side, target;
	float accel, fuel;  // m/s², s of burn left
	float hp;
	float damage, blast;  // warhead HP, blast radius m
	bool nuclear;
	double launched;  // s
	bool dead = false;
	// Who senses it (refreshed each sensor pass, battle_sensors.cpp): ships that see it themselves,
	// proximity groups that pool it, and whether the defending side's fleet picture has it.
	std::vector<int> seenBy, seenGroups;
	bool seenFleet = false;
	bool seeker = false;  // its own seeker has the target this tick
};

struct BattleEvent {  // for the front end: where to draw hits and explosions
	enum Type : int { Bounce = 0, Penetration = 1, Destroyed = 2, Impact = 3, Takeover = 4, Defeated = 5, BrokenUp = 6,
					  Revived = 7, Recycled = 8, RelayTaken = 9, RelayLost = 10, ShieldHit = 11, Beam = 12, Burst = 13,
					  Launch = 14, Blast = 15, Nuke = 16, Intercept = 17, EmPulse = 18, Built = 19 };
	// Revived: a derelict was recrewed and is a working ship again (maybe on the other side).
	// Destroyed: the ship is disabled (a derelict, or straight to debris on overkill). BrokenUp: it fell
	// apart into debris. Takeover: `ship` is the side's new mothership. Defeated: `ship` is the side.
	// RelayTaken / RelayLost: `ship` is the relay index; pos is the relay.
	// ShieldHit: the shield stopped a shot at `pos`. Beam: a laser from `from` to `pos` (`ship` is
	// the target, or -1 for a miss). Burst: a plasma bolt bursting at `pos`, `size` its splash radius.
	// Launch: a missile leaves `ship`. Blast: a conventional warhead (size: blast radius). Nuke: a
	// nuclear one. Intercept: point defence or an EM pulse killed a missile. EmPulse: `ship` pulsed.
	// Built: a yard finished `ship`, which has just joined the battle at `pos`.
	Type type;
	Vec3 pos;
	float size;  // m, rough scale of the effect
	int ship;
	Vec3 from{};  // Beam only
};

struct Track {  // what one side knows about one ship (shared over the fleet data link)
	bool known = false;
	bool fresh = false;  // detected on the latest sensor pass
	uint8_t bands = 0;   // Sense bits: 1 visual, 2 thermal, 4 radar, 8 lidar, 16 EM, 32 grav
	double seen = -1;    // battle time of the last detection
	Vec3 pos;            // estimated centre of mass when last seen: off by up to `error`
	float error = 0;     // m, how far off `pos` may be
	bool classKnown = false;  // seen by eye, radar or lidar: its hull class is known
	b3Vec3 vel{};
};

// Sensor bands, as bits in Track::bands and Battle::shipDetects.
enum Sense : uint8_t { kSenseVisual = 1, kSenseThermal = 2, kSenseRadar = 4, kSenseLidar = 8, kSenseEM = 16, kSenseGrav = 32 };

struct Occluder {  // a sphere that blocks line of sight (asteroids; filled by the map)
	Vec3 center;
	double radius;
};

struct ScriptMessage {  // a log line or an error from a unit script, for the front end
	int ship;
	bool error;
	std::string text;
};

// Economy (battle_economy.cpp, docs/economy.md). Amounts are whole tonnes.
enum Resource : int { kGas = 0, kMetal = 1, kResourceCount = 2 };

struct SourceRef {  // where a harvester gathers
	enum Kind : int { None = -1, Nebula = 0, Asteroid = 1, Wreck = 2 };
	int kind = None;
	int index = -1;  // into nebulae(), asteroids() or salvage()
};

struct Salvage {  // what is left to salvage in one wreck section
	uint32_t debris;  // the section's debris catalogue id
	int ship;         // the ship it came from
	long long metal, gas;  // tonnes; the gas leaks away (half-life Battle::kWreckGasHalfLife)
};

enum class EconTask : uint8_t { None, Harvest, Ferry, Unload };
// Wreck jobs (docs/wrecks.md). Refurbish and Recycle tow a derelict to a yard, which does the work.
enum class Job : uint8_t { None, Repair, Recrew, Rescue, Tow, Refurbish, Recycle };
// What a yard is doing to a ship in its reach.
enum class YardWork : uint8_t { None, Refit, Recycle };

struct FireResult {
	int ship = -1;  // -1: the shot hit nothing
	HitReport hit;
};

class Battle {
public:
	static constexpr float kDt = 1.0f / 30.0f;
	static constexpr int kSubSteps = 4;

	struct Settings {
		int workers = 4;
		uint64_t seed = 42;
		int shipsPerSide = 40;
		int debrisPieces = 200000;
		double debrisFieldHalf = 12000.0;  // m
		bool autoFire = true;  // default fire control: guns shoot the nearest enemy in range
		int thinkEvery = 10;   // ticks between a unit's script turns (staggered across units)
		int scriptBudget = 20000;
		bool avoidance = true;  // ships steer to avoid each other (rams excepted)
		bool uplink = true;     // false: every ship is always linked (a perfect fleet data link)
		bool cruiseDrive = true;  // long move orders engage the cruise drive
		bool activity = true;     // false: every ship is always hot (full work every tick)
		double fleetGap = 40000;  // m between the two fleets at the start
		// Support ships per side, placed beside the fleet (economy). Not part of shipsPerSide.
		int harvesters = 0, transports = 0, drones = 0, tenders = 0;
		long long startGas = 0, startMetal = 0;  // tonnes in each side's mothership depot
		double startReserve = 0.5;  // share of their berths each ship starts with as crew reserve
	};

	// `hulls` are the available designs, smallest first. Each side gets a mix, mostly small craft.
	// With a map, fleets start at its spawn points and it supplies asteroids, nebulae and debris
	// fields (Settings::debrisPieces is then unused). Without one: open space and a debris field
	// around the origin.
	Battle(const Settings& settings, std::vector<HullDef> hulls, const MapDef* map = nullptr);
	~Battle();

	// Advance one fixed 30 Hz tick.
	void step();

	uint64_t tick() const { return tick_; }
	double time() const { return tick_ * (double)kDt; }

	const std::vector<HullDef>& hulls() const { return hulls_; }
	int shipCount() const { return (int)ships_.size(); }
	int shipHull(int ship) const { return ships_[ship].hull; }
	int shipSide(int ship) const { return ships_[ship].side; }
	ShipView shipView(int ship) const;
	const ShipSystems& shipSystems(int ship) const { return ships_[ship].sys; }
	// Out of action: a derelict or broken up. A derelict is a disabled hull that holds together, keeps
	// its modules, crew and cargo, drifts, and can be salvaged; broken up, it is debris (docs/wrecks.md).
	bool shipWrecked(int ship) const { return ships_[ship].wrecked; }
	bool shipDerelict(int ship) const { return ships_[ship].derelict; }
	bool shipBroken(int ship) const { return ships_[ship].broken; }
	int shipCrew(int ship) const { return ships_[ship].crew; }  // aboard: crew, or survivors on a derelict
	int shipCrewMax(int ship) const { return hulls_[ships_[ship].hull].crew; }
	int shipAim(int ship) const { return ships_[ship].aim; }  // -1: no target

	const std::vector<Projectile>& projectiles() const { return projectiles_; }
	// Events from the last step() (hits, kills). Cleared at the start of each step.
	const std::vector<BattleEvent>& events() const { return events_; }
	struct Totals {
		long roundsFired = 0, hits = 0, penetrations = 0, shipsDestroyed = 0, wreckPieces = 0;
		long impacts = 0, rams = 0;  // collisions that did damage; rams that reached their target
		long derelicts = 0, brokenUp = 0;  // ships disabled as derelicts; ships (or derelicts) broken up
		long crewLost = 0;                 // killed in action, in break-ups, or as survivors on derelicts
		long revived = 0, captured = 0;    // derelicts recrewed; of those, ones taken from the other side
		long recycled = 0, rescued = 0, prisoners = 0;
		long built = 0;                    // ships finished by yards
		long gDeaths = 0;                  // of those, killed by acceleration
		long beams = 0, beamHits = 0, shieldStops = 0, splashHits = 0;
		long missilesLaunched = 0, missileHits = 0, missilesShotDown = 0, missilesPulsed = 0, missilesLost = 0, nukes = 0;
		double shieldAbsorbed = 0;  // HP of damage shields took
	};
	const Totals& totals() const { return totals_; }

	// Player orders. A move order takes priority over the ship's script until the ship arrives.
	// `speed` caps the autopilot (m/s); 0 picks it: the hull's combat speed for short moves, the
	// cruise drive's top speed for long ones. Flight is Newtonian (battle_flight.cpp): the ship
	// keeps its momentum, and every change of speed or direction is a burn.
	void orderMove(int ship, const Vec3& target, float speed = 0);
	void orderStop(int ship);
	// Ram: fly into `target` at full speed, leading it; avoidance is off for that one ship.
	// Cleared by a move/stop order, on impact with the target, or when its track is lost.
	// A player ram outranks the script like a move order; a script ram (`player` false) does not.
	void orderRam(int ship, int target, bool player = true);
	int shipRamTarget(int ship) const { return ships_[ship].ramTarget; }
	// Attack: guns prefer `target`, and the ship closes to about 80% of its gun range of it (through
	// the map, around rocks). Outranks the script like a move order; cleared by move/stop/ram or
	// when the target dies or its track is lost.
	void orderAttack(int ship, int target);
	// A long attack run flies past the target and brakes beyond it: the braking burn points the nose
	// and the bow guns at the target instead of showing it the thin stern (docs/flight.md).
	bool shipFlyPast(int ship) const { return ships_[ship].flyPast; }
	// Hide: fly to the far side of the nearest rock big enough for cover from the nearest known
	// enemy, and stay there as the enemy moves. Rocks block every band but grav, so a ship that also
	// runs cold drops off all the enemy's other sensors. False if there is no enemy to hide from or no rock.
	// A player hide outranks the script like a move order; cleared by move/stop/attack/ram.
	bool orderHide(int ship, bool player = true);
	bool shipHiding(int ship) const { return ships_[ship].hiding; }
	// Script approach: like an attack order's course (fly-past included), below the player's orders.
	void scriptApproach(int ship, int target);
	// Circle an enemy at `radius` m (0: 70% of gun range), guns on it. Script orbit(id, radius); an
	// attack order does the same once it is in range.
	void scriptOrbit(int ship, int target, float radius);
	int shipOrbiting(int ship) const { return ships_[ship].orbiting; }
	// Where gun module `m` points, hull space (unit). What Godot draws the turrets from.
	b3Vec3 gunDir(int ship, int m) const { return ships_[ship].gunDir[m]; }
	int shipAttackTarget(int ship) const { return ships_[ship].playerAim; }
	void setFireAtWill(int ship, bool on) { if (ship >= 0 && ship < (int)ships_.size()) ships_[ship].fireAtWill = on; }
	bool shipFireAtWill(int ship) const { return ships_[ship].fireAtWill; }
	// Player hold fire: guns stay quiet whatever the script says, except at an attack-order target.
	void setHoldFire(int ship, bool on) { if (ship >= 0 && ship < (int)ships_.size()) ships_[ship].holdFire = on; }
	bool shipHoldFire(int ship) const { return ships_[ship].holdFire; }
	// Weapons and defences (docs/weapons.md). Shields, ammunition and laser locks.
	float shipShield(int ship) const { return ships_[ship].sys.shield; }
	float shipShieldMax(int ship) const { return ships_[ship].sys.shieldMax; }
	float shipAmmo(int ship, int family) const { return ships_[ship].sys.ammo[family]; }
	// Module targeting: railguns and lasers aim at the nearest working module of this type on their
	// target instead of its centre (ModuleType::Count: the centre). A player order like attack.
	void setTargetModule(int ship, ModuleType type) { if (ship >= 0 && ship < (int)ships_.size()) ships_[ship].targetModule = type; }
	ModuleType shipTargetModule(int ship) const { return ships_[ship].targetModule; }
	// Laser lock or railgun charge built so far on a module, seconds.
	float shipLock(int ship, int module) const { return ships_[ship].lock.empty() ? 0.0f : ships_[ship].lock[module]; }
	bool shipInCombat(int ship) const { return time() - ships_[ship].lastCombat < kOutOfCombat; }
	static constexpr double kOutOfCombat = 20.0;  // s with no shots fired or taken
	static constexpr double kShieldDelay = 3.0;   // s after a shield hit before it regenerates
	// Seconds for an empty pool to refill out of combat: energy, kinetic, missiles.
	static constexpr double kRestock[kFamilyCount] = {20.0, 120.0, 300.0};
	static constexpr double kLockRate = 0.05;  // rad/s of crossing that doubles a laser's lock time
	// Missiles (battle_missiles.cpp). Launchers fire conventional missiles on their own; a nuclear
	// warhead goes only on an order, after it has been loaded. Loading one costs kNukeGas and
	// kNukeMetal tonnes from the ship's own depot, or else from its side's mothership's.
	const std::vector<Missile>& missiles() const { return missiles_; }
	bool loadNuke(int ship);
	int shipNukes(int ship) const { return ships_[ship].nukes; }
	// Fire a loaded nuke at `target` from a working launcher; false if there is none, no nuke or no track.
	bool launchNuke(int ship, int target);
	static constexpr long long kNukeGas = 4000, kNukeMetal = 6000;  // tonnes
	static constexpr int kMaxNukes = 2;              // per launcher
	static constexpr float kNukeDamage = 150000;     // HP at ground zero
	static constexpr float kNukeBlast = 3000;        // m
	// A missile's seeker sees a frigate-sized hull (radar) or a frigate at full burn (heat) at
	// kSeeker; smaller and colder targets much closer. Beyond it, it flies on the launching side's
	// track over the datalink; with neither it coasts. Launchers do not fire at a target their
	// seeker would not pick up from kSeekerMinLock out (a cold fighter, say).
	static constexpr double kSeeker = 10000;         // m
	static constexpr double kSeekerMinLock = 3000;   // m
	double seekerReach(int target) const;            // m, how far a seeker sees ship `target` now
	static constexpr double kMissileLife = 120;      // s before a missile that missed self-destructs
	static constexpr float kMissileRadius = 3;       // m, what point defence has to hit
	// How missiles and slugs show on sensors: size by eye and radar, heat (a burning motor is hot).
	static constexpr double kMissileLength = 6, kMissileBurnHeat = 2e9, kMissileColdHeat = 1e6;  // m, W
	static constexpr double kSlugLength = 1, kSlugHeat = 1e6;
	// Whether `ship` knows of missile `mi`: it sees it itself, its group pools it, or (linked and
	// listening) the fleet picture has it. Point defence, EM and evasion only act on what is known.
	bool missileSeen(int ship, const Missile& mi) const;
	// Evasion (battle_evasion.cpp): a ship that sees a missile coming for it, a mass-driver slug on a
	// line through it, or that is being hit, adds a jink to its steering (on top of collision
	// avoidance): a sideways burn that changes direction every few seconds, or for a slug, straight
	// off its line. Agile ships get well clear; a capital ship barely moves. On by default.
	void setEvade(int ship, bool on) { if (ship >= 0 && ship < (int)ships_.size()) ships_[ship].evade = on; }
	bool shipEvade(int ship) const { return ships_[ship].evade; }
	bool shipEvading(int ship) const { return ships_[ship].evading; }
	struct Threat {
		int kind;  // 0 missile, 1 mass-driver slug, 2 an enemy lidar painting us (a laser's lock)
		bool nuclear;
		Vec3 pos;
		b3Vec3 vel;
		double dist;  // m now
		double eta;   // s to closest approach
		double miss;  // m it would pass from the centre if nobody moved
	};
	// What is coming at `ship`, as far as it or its group can sense: missiles aimed at it within
	// kThreatRange, enemy slugs that would pass within its length plus kSlugMargin in the next
	// kSlugWarning seconds, and enemy lidar painting it (pos: where it hears the painter).
	void threats(int ship, std::vector<Threat>& out) const;
	static constexpr double kThreatRange = 20000;  // m
	static constexpr double kSlugWarning = 40;     // s
	static constexpr double kSlugMargin = 100;     // m
	static constexpr double kJinkPeriod = 3;       // s between changes of direction
	// Set a ship's shield and ammunition (tests and scenarios).
	void setShield(int ship, float points) { ships_[ship].sys.shield = std::min(points, ships_[ship].sys.shieldMax); }
	void setAmmo(int ship, int family, float units) { ships_[ship].sys.ammo[family] = units; }
	void addProjectile(const Projectile& p) { projectiles_.push_back(p); }  // a round from nowhere (tests)
	// Teleport a ship (scenario setup and tests).
	void placeShip(int ship, const Vec3& position, b3Quat rotation, b3Vec3 velocity);

	// Unit scripts (Luau). Loading a name that exists replaces it (hot reload). Returns false
	// with `error` on a compile or load error; the old version keeps running.
	bool loadScript(const std::string& name, const std::string& source, std::string& error);
	bool setShipScript(int ship, const std::string& name);  // "" turns scripting off for it
	std::string shipScript(int ship) const;
	bool shipHasPlayerOrder(int ship) const { return ships_[ship].playerOrder; }
	// Logs and errors from the last step's script turns.
	const std::vector<ScriptMessage>& scriptMessages() const { return scriptMessages_; }
	int lastScriptCost() const { return lastScriptCost_; }  // worst budget use in the last step

	// Sensors. A side's tracks (indexed by ship) are what its uplinked ships see together: the
	// player's picture. A ship's own picture is `knowledge(ship)`: the side's while it is linked,
	// otherwise only what its own sensors saw. Guns, scripts and rams use `knowledge`.
	const std::vector<Track>& tracks(int side) const { return tracks_[side]; }
	const std::vector<Track>& knowledge(int ship) const {
		return ship < (int)linked_.size() && (!linked_[ship] || ships_[ship].emcon >= 2) ? localTracks_[ship] : tracks_[ships_[ship].side];
	}
	// Emission control (docs/sensors.md). 0: everything on, radar pinging and jammer allowed.
	// 1 (default): radar off. 2: uplink receive-only (takes orders and the fleet picture, shares
	// nothing, relays nothing, makes no uplink chatter). 3: silent, off the uplink entirely.
	// Lidar paints only the gun target, and only at EMCON 1 or less.
	void setEmcon(int ship, int level);
	int shipEmcon(int ship) const { return ships_[ship].emcon; }
	void setJamming(int ship, bool on);  // needs a jammer and EMCON 0
	bool shipJamming(int ship) const { return ships_[ship].jamming && ships_[ship].emcon == 0 && ships_[ship].sys.jamRange > 0; }
	// A laser's lock-on: this ship's own lidar has `target` painted (last pass).
	bool locked(int ship, int target) const { return (shipDetects(ship, target) & kSenseLidar) != 0; }
	float shipEmission(int ship) const;  // m: how far a reference passive sensor hears it on EM
	double shipGravSignal(int ship) const;  // N: mass times acceleration, as a grav sensor sees it
	static constexpr double kGravEvery = 5.0;  // s between grav sensor passes
	// A ship's own signature, as the distance reference enemy sensors would pick it up at in open
	// space right now: a frigate's eye and heat sensor (kRefPassive), a cruiser's radar (kRefRadar),
	// a frigate's EM listening (shipEmission) and a capital ship's grav sensor (kRefGrav). Rocks and
	// nebulae cut all but grav. Radar counts a friendly jammer's screen.
	struct Signature {
		double visual = 0, thermal = 0, radar = 0, em = 0, grav = 0;  // m
	};
	Signature signature(int ship) const;
	static constexpr double kRefPassive = 40000, kRefRadar = 150000, kRefGrav = 300000;  // m
	// Bands the other side's fleet picture has `ship` in on the latest pass (0: not seen now).
	uint8_t spottedBy(int ship) const {
		const auto& tr = tracks_[1 - ships_[ship].side];
		return ship < (int)tr.size() && tr[ship].known && tr[ship].fresh ? tr[ship].bands : 0;
	}

	// Uplink (battle_uplink.cpp). Each side has a mothership, the root of its uplink chain. Ships
	// with an uplink module relay to each other within range (the shorter of the two ranges);
	// ships without one (fighters) join through any linked uplink ship within its range. A linked
	// ship shares its sensors with the fleet and takes player orders; a cut-off ship runs on its
	// script and its own sensors. If the mothership is lost, the biggest ship with a working
	// command uplink takes over after kTakeover seconds; with none left, the side is defeated.
	bool shipLinked(int ship) const { return ship >= (int)linked_.size() || linked_[ship]; }
	int uplinkParent(int ship) const { return ship < (int)uplinkParent_.size() ? uplinkParent_[ship] : -1; }
	int mothership(int side) const { return mothership_[side]; }
	bool takeoverPending(int side) const { return time() < takeoverUntil_[side]; }
	bool sideDefeated(int side) const { return defeated_[side]; }
	// A crewed ship with no working life support keeps its routine but takes no new orders.
	bool playerCanCommand(int ship) const { return !ships_[ship].wrecked && shipLinked(ship) && ships_[ship].sys.lifeSupport; }
	// Link range between a relay and another ship (the other's own range, if it has an uplink).
	static double LinkReach(double relay, double other);
	// Would this ship be on the chain at p, given where the linked ships are now? (Move-order hint.)
	bool linkableAt(int ship, const Vec3& p) const;
	// The proximity group a ship is in (named by its lowest ship index; -1 if gone). Its members pool
	// their sensors; the mothership's group is the side's picture.
	int shipGroup(int ship) const { return ship < (int)group_.size() ? group_[ship] : -1; }
	// Orders take time to travel the uplink web: kUplinkSpeed metres a second along the relay path
	// from the mothership. `command` queues an order for `ship` (it runs when it arrives, if the ship
	// is still on the uplink then); orderDelay is how long one sent now would take.
	static constexpr double kUplinkSpeed = 20000.0;
	double orderDelay(int ship) const { return ship < (int)linkDist_.size() ? linkDist_[ship] / kUplinkSpeed : 0.0; }
	void command(int ship, std::function<void()> order);
	int ordersInFlight(int ship) const;
	static constexpr double kTakeover = 10.0;  // s for a new mothership to take command

	// Map: a sphere centred on the origin. Move orders are kept inside it.
	static constexpr double kMapRadius = 1.0e6;  // m (2000 km across)
	Vec3 clampToMap(const Vec3& p) const;
	// The map's rocks and clouds (battle_map.cpp). Asteroids are solid static spheres that also
	// block sensors; nebulae shorten sensor ranges for lines that pass through them.
	const std::vector<AsteroidDef>& asteroids() const { return nav_.obstacles(); }
	const std::vector<NebulaDef>& nebulae() const { return nebulae_; }
	// Subspace relays (battle_uplink.cpp): held by a ship with a working uplink inside the relay's
	// radius while no enemy is. Ships within its range join the uplink through it as if they were
	// beside the mothership (no order delay). setRelays replaces the map's (tests).
	const std::vector<RelayDef>& relays() const { return relays_; }
	void setRelays(std::vector<RelayDef> r) { relays_ = std::move(r); relayHolder_.assign(relays_.size(), -1); }
	int relayHolder(int relay) const { return relay >= 0 && relay < (int)relayHolder_.size() ? relayHolder_[relay] : -1; }
	int relaySide(int relay) const { int h = relayHolder(relay); return h < 0 ? -1 : ships_[h].side; }
	// A ship's planned course: waypoints around asteroids, the last one its destination.
	const std::vector<Vec3>& shipPath(int ship) const { return ships_[ship].path; }
	int shipLeg(int ship) const { return ships_[ship].leg; }
	bool shipHasTarget(int ship) const { return ships_[ship].hasTarget; }
	// Sensor range factors (visual, thermal) for a line from a to b through the nebulae.
	void nebulaFactor(const Vec3& a, const Vec3& b, double& visual, double& thermal) const;

	// Cruise drive, a torch (battle_cruise.cpp). A move order farther than kCruiseMinDistance spools
	// the drive (guns off, hot); then it boosts the main engines to kCruiseAccel. The ship stays in
	// the physics world: it keeps its speed when the drive cuts out and must flip and burn to stop,
	// and it can be hit and can collide. The autopilot burns up to kCruiseSpeed and brakes on the
	// torch too; the drive disengages once the ship is close and slow. While burning it glows on
	// thermal sensors across much of the map; coasting with the drive engaged it is only warm.
	enum class Cruise : uint8_t { Off, Spooling, Cruising };
	Cruise shipCruise(int ship) const { return ships_[ship].cruise; }
	float shipCruiseSpeed(int ship) const { return ships_[ship].cruiseV; }  // m/s now, while cruising
	static constexpr double kCruiseMinDistance = 30000;  // m
	static constexpr double kCruiseSpool = 8.0;          // s
	static constexpr double kCruiseSpeed = 10000;        // m/s, the autopilot's top speed on the drive
	static constexpr double kCruiseAccel = 50;           // m/s² (about 5 g); crews hold it to their g tolerance
	static constexpr double kCruiseHeat = 25.0;          // times the ship's full-burn heat, at full torch
	// Newtonian flight (battle_flight.cpp). Nothing slows a ship but its own burns; this is only a
	// sanity limit for the physics engine (Box3D's default is 400 m/s).
	static constexpr double kMaxSpeed = 30000;  // m/s
	float shipSpeedCap(int ship) const { return ships_[ship].speedCap; }  // the order's cap, 0 auto
	float shipThrottle(int ship) const { return ships_[ship].throttle; }  // main drive in use, 0..1
	float shipRcs(int ship) const { return ships_[ship].rcs; }            // thrusters in use, 0..1
	// Acceleration the ship's own drive and thrusters gave it last tick (m/s², not counting impacts).
	float shipAccel(int ship) const { return ships_[ship].accelNow; }
	// Crew g-limits (docs/flight.md). The crew take HullDef::gTolerance indefinitely; above it they
	// die at a rate that grows with the square of the excess. The autopilot keeps burns to `limit`
	// times the tolerance: 1 by default, more for an emergency burn that will cost lives.
	static constexpr double kG = 9.81;
	void setGLimit(int ship, float limit);
	float shipGLimit(int ship) const { return ships_[ship].gLimit; }
	float shipG(int ship) const { return ships_[ship].accelNow / (float)kG; }
	float shipGTolerance(int ship) const { return hulls_[ships_[ship].hull].gTolerance; }
	static constexpr double kGDeathRate = 0.02;  // share of the crew a second at twice the tolerance
	void setRunCold(int ship, bool cold);
	bool shipCold(int ship) const { return ships_[ship].sys.cold; }
	float shipHeat(int ship) const;  // W, thermal signature
	void setOccluders(std::vector<Occluder> occluders) { occluders_ = std::move(occluders); }
	// Bands (Sense bits) ship `ship`'s own sensors saw `target` in on the last pass,
	// whether or not it is on the uplink. 0: not seen by this ship itself.
	uint8_t shipDetects(int ship, int target) const {
		size_t n = ships_.size(), k = (size_t)ship * n + target;
		return k < ownDetect_.size() ? ownDetect_[k] : 0;
	}
	// How far `ship` sees a ship of hull `hull` by eye in open space, and by heat for a target
	// giving off `heat` watts (nebulae and rocks cut both).
	double visualReach(int ship, int hull) const;
	double thermalReach(int ship, double heat) const;
	// Activity levels (battle_activity.cpp, docs/scale.md): only ships near the action get the full
	// work every tick. Decided at each sensor pass, from the sim state alone (never the camera), so
	// it is deterministic.
	// Hot: an enemy within kHotRange, in combat, or on an attack, ram, wreck or tow job. Everything
	//   runs at full rate.
	// Warm: out of contact but busy (moving, harvesting, ferrying). Steering and physics as usual;
	//   no fire control; scripts think and own sensors sweep once a second.
	// Cold: out of contact, idle and at rest, with nothing moving near it. Also no steering (it
	//   would only hold still); it drifts in the physics world as before.
	enum class Activity : uint8_t { Hot, Warm, Cold };
	Activity shipActivity(int ship) const { return ships_[ship].activity; }
	static constexpr double kHotRange = 100000;     // m to the nearest enemy
	static constexpr double kQuietRange = 5000;     // m: a cold ship has nothing moving this close
	static constexpr int kWarmThinkEvery = 30;      // ticks between a warm or cold ship's script turns
	static constexpr int kWarmSenseEvery = 5;       // sensor passes between a warm ship's own sweeps
	static constexpr int kSenseEvery = 6;         // ticks between sensor passes
	static constexpr double kTrackMemory = 30.0;  // s a lost track is kept (dead reckoning)

	// Test shot: a ray from `origin` along unit `dir`; damages the first ship it reaches.
	// Weapons (M1 step 3) will go through the same hit path.
	FireResult fire(const Vec3& origin, b3Vec3 dir, const Shot& shot);

	// Economy (battle_economy.cpp). Ships carry cargo in holds (gas and metal together, up to the
	// hold capacity) and keep pools in depots (each resource up to the depot capacity). Both add
	// their mass to the ship. Scoops and mining rigs gather automatically whenever a source is in
	// reach and the hold has room; the orders below move ships between sources and depots.
	static constexpr int kEconEvery = 30;            // ticks between economy passes (1 s)
	static constexpr double kWreckGasHalfLife = 300; // s
	static constexpr double kSalvageMetalShare = 0.25;  // of a wrecked ship's mass, as metal
	static constexpr double kSalvageGasShare = 0.03;    // ... and as fresh gas
	long long shipCargo(int ship, int resource) const { return ships_[ship].cargo[resource]; }
	long long shipPool(int ship, int resource) const { return ships_[ship].pool[resource]; }
	float shipHoldCapacity(int ship) const { return ships_[ship].sys.holdCapacity; }
	float shipDepotCapacity(int ship) const { return ships_[ship].sys.depotCapacity; }
	float shipMass(int ship) const { return ships_[ship].mass; }  // kg, with cargo
	void setPool(int ship, long long gas, long long metal);   // scenario setup and tests
	void setCargo(int ship, long long gas, long long metal);  // scenario setup and tests
	// Take `gas` and `metal` tonnes from this ship's depot (a mothership or flagship) for
	// something it builds or fires. All or nothing: false, and nothing taken, if it lacks either.
	bool spend(int ship, long long gas, long long metal);
	// Harvest: gather `want` (kGas, kMetal, or -1 for whatever the ship can) from `source` (or the
	// nearest source that has some when none is given), go back to the nearest depot with room
	// when the hold is full, unload, and go again. Outranks the script like a move order.
	void orderHarvest(int ship, int want = -1, SourceRef source = {});
	// Ferry: load at depot ship `from`, unload at depot ship `to`, repeat (transports and drones).
	void orderFerry(int ship, int from, int to);
	// Unload at `depot` (-1: the nearest one with room), then idle.
	void orderUnload(int ship, int depot = -1);
	EconTask shipTask(int ship) const { return ships_[ship].task; }
	bool shipReturning(int ship) const { return ships_[ship].phase == 1; }  // heading to unload
	SourceRef shipSource(int ship) const { return ships_[ship].source; }
	int shipDock(int ship) const { return ships_[ship].dock; }  // depot it is heading to or at, -1 none
	// Salvage left in each wreck: a derelict's whole hull (entry `debris` is kNoDebris) or a
	// broken-up section. Entries are never removed (sources are referred to by index).
	const std::vector<Salvage>& salvage() const { return salvage_; }
	static constexpr uint32_t kNoDebris = UINT32_MAX;
	int shipSalvage(int ship) const;  // salvage entry of a derelict, or -1
	long long asteroidReserve(int asteroid, int resource) const { return reserve_[asteroid][resource]; }
	Vec3 salvagePosition(int salvage) const;
	double salvageRadius(int salvage) const;  // m: half a derelict's length, 0 for a section
	// Index of the gas nebula containing `p`, or -1.
	int gasNebulaAt(const Vec3& p) const;
	// Uplink reach factor for a link from a to b through the nebulae (1: undisturbed).
	double uplinkFactor(const Vec3& a, const Vec3& b) const;

	// Wrecks: repair, crew and salvage work (battle_wrecks.cpp, docs/wrecks.md). Jobs outrank the
	// script like a move order; a move, stop, attack, ram or economy order cancels them.
	static constexpr double kRepairMetal = 0.03;      // metal (t) to repair a whole structure, per tonne of ship
	static constexpr double kRecycleExtra = 0.25;     // recycling at a yard gives this share of the mass on top of the salvage
	static constexpr int kCrewTransferRate = 10;      // crew a second moved by a recrew or rescue
	static constexpr double kReviveCrewShare = 0.25;  // crew share a derelict needs (and structure above 0) to run again
	static constexpr double kTowGap = 300;            // m between hulls when a tow is attached
	// Repair `target` (friendly, or any derelict): structure first, then modules, paid in metal
	// from this ship's depot or hold. Needs a repair bay.
	void orderRepair(int ship, int target);
	// Recrew `target` from this ship's crew reserve: a friendly ship short of crew, or a derelict
	// (repaired above zero structure, by this ship if it has a repair bay). Enemy survivors are
	// taken prisoner first; with a quarter of its crew aboard a derelict runs again, on our side.
	void orderRecrew(int ship, int target);
	// Take the survivors off a derelict: ours into this ship's reserve, the enemy's as prisoners.
	void orderRescue(int ship, int target);
	// Tow derelict `target` to `to` (ships with a repair bay are tugs).
	void orderTow(int ship, int target, const Vec3& to);
	// Tow `target` into the reach of `yard` (a friendly ship with a repair bay; -1: the nearest),
	// which repairs it to full and recrews it (refurbish), or strips it for metal (recycle).
	void orderRefurbish(int ship, int target, int yard = -1);
	void orderRecycle(int ship, int target, int yard = -1);
	Job shipJob(int ship) const { return ships_[ship].job; }
	int shipJobTarget(int ship) const { return ships_[ship].job == Job::None ? -1 : ships_[ship].jobTarget; }
	int shipTowing(int ship) const { return ships_[ship].towing; }
	int shipTowedBy(int ship) const { return ships_[ship].towedBy; }
	int shipReserve(int ship) const { return ships_[ship].reserve; }  // spare crew aboard
	int shipBerths(int ship) const { return hulls_[ships_[ship].hull].berths; }
	YardWork shipYardWork(int ship) const { return ships_[ship].yardWork; }  // being refitted or recycled
	int shipYard(int ship) const { return ships_[ship].yardWork == YardWork::None ? -1 : ships_[ship].yardBy; }
	void setReserve(int ship, int crew);  // scenario setup and tests

	// Production (battle_production.cpp, docs/economy.md). A yard is a ship with a depot and a
	// repair bay (the mothership, cruisers); it builds hulls up to kYardSizeShare of its own length.
	// Each yard works through its own queue, one ship at a time. A job is paid from the yard's depot
	// and its crew comes from the yard's reserve when the job reaches the head of the queue; until
	// both are there it waits. Work goes at the yard's working repair rate (a damaged yard is
	// slower), kBuildRate being the reference. A finished ship appears beside the yard at the next
	// sensor pass, moving with it, running the script named after its role (else "default").
	static constexpr double kYardSizeShare = 0.5;
	static constexpr double kBuildRate = 400;       // repair rate (HP/s) the build times are quoted at
	static constexpr double kBuildBase = 10;        // s of work for any hull, plus metal / kBuildMetalPerSec
	static constexpr double kBuildMetalPerSec = 50;
	struct BuildCost {
		long long gas = 0, metal = 0;
		int crew = 0;
		double seconds = 0;  // of work at kBuildRate
	};
	BuildCost buildCost(int hull) const;  // metal 10 * sqrt(tonnes), gas a fifth of that
	bool isYard(int ship) const;
	bool canBuild(int yard, int hull) const;  // a yard, working, and the hull is small enough (not cost)
	// Queue a hull at a yard (goes through `command` from the front end). False if it can't build it.
	bool orderBuild(int yard, int hull);
	// Drop job `index` of the yard's queue (0 is the one under way); a paid job is refunded.
	void cancelBuild(int yard, int index);
	struct BuildJob {
		int hull;
		double left;        // s of work left at kBuildRate
		bool paid = false;  // resources and crew taken
	};
	const std::vector<BuildJob>& buildQueue(int yard) const { return ships_[yard].builds; }
	// The head job is waiting for resources or crew (it has not been paid for).
	bool buildWaiting(int yard) const { return !ships_[yard].builds.empty() && !ships_[yard].builds[0].paid; }
	static constexpr int kMaxBuildQueue = 10;

	// Debris for drawing: awake pieces, plus cold pieces whose path is inside the box now.
	struct DebrisView {
		Vec3 pos;
		b3Quat rot;
		b3Vec3 half;  // box half extents for wreck sections, radius in all three for rocks
		int kind;     // 0 rock, 1 ship fragment, 2 wreck section
		uint32_t sourceShip;
	};
	void debrisNear(const AABB& box, std::vector<DebrisView>& out);

	const DebrisCatalogue& debris() const { return *debris_; }
	double lastStepMs() const { return lastStepMs_; }
	uint64_t stateHash() const;

private:
	struct Ship {
		BodyHandle body;
		int hull;
		int side;
		bool hasTarget;
		Vec3 target;
		ShipSystems sys;
		bool wrecked = false;        // out of action: derelict or broken up
		bool derelict = false;       // disabled, hull intact, still a physics body
		bool broken = false;         // broken up into debris: no body
		int crew = 0;                // aboard (survivors on a derelict)
		float crewLoss = 0;          // casualties owed, carried between ticks (whole people are taken)
		float lastStructure = 0;     // structure at the last crew pass
		int salvage = -1;            // a derelict's salvage entry
		// Wreck jobs and crew reserve
		Job job = Job::None;
		int jobTarget = -1, jobYard = -1;
		Vec3 jobPoint{};
		int towing = -1, towedBy = -1;  // tow line: target, tug
		float tether = 0;               // m between centres when the tow was attached
		int reserve = 0;                // spare crew
		float training = 0;             // new crew trained, carried between seconds
		float repairDebt = 0;           // metal owed for repairs, carried between seconds
		YardWork yardWork = YardWork::None;
		int yardBy = -1;
		long long recycleLeft = -1;     // metal still to strip at a yard (-1: not started)
		std::vector<BuildJob> builds;   // production queue, head first
		bool recycled = false;
		ShipView last;               // pose when it broke up
		int aim = -1;                // ship index the guns are on
		std::vector<float> cooldown; // per module (guns), seconds until the next round
		std::vector<b3Vec3> gunDir;  // per module (guns), where the mount points, hull space
		b3Vec3 bearing{0, 0, 1};     // hull-space direction the ship turns onto its target (gunBearing)
		int orbiting = -1;           // ship being circled, -1 none (docs/flight.md)
		float orbitRadius = 0;       // m
		float orbitSpin = 1;         // which way round; flips when a rock is in the way
		int script = -1;
		bool playerOrder = false;
		bool fireAtWill = true;  // the script's choice
		bool holdFire = false;   // the player's hold-fire order; wins over the script
		int scriptAim = -1;
		int playerAim = -1;  // attack order
		int scriptApproach = -1;  // script approach(id): close on this ship as an attack order would
		bool flyPast = false;     // this attack run passes the target and brakes beyond it, nose on
		b3Vec3 passDir{};         // the direction of the run
		bool hiding = false;      // hide order: keep a rock between the ship and the nearest enemy
		float throttle = 0;  // share of main thrust in use, for heat
		float rcs = 0;       // share of thruster force and torque in use, for heat
		float accelNow = 0;  // m/s², from the ship's own thrust last tick
		float speedCap = 0;  // m/s, the move order's speed limit; 0 automatic
		bool vectoring = false;  // nose turned along a big burn (flip and burn)
		bool braking = false;    // on the stopping curve for the current course
		float gLimit = 1;        // burns kept to this many times the crew's g tolerance
		float gLoss = 0;         // casualties owed to g, carried between ticks
		int ramTarget = -1;
		Cruise cruise = Cruise::Off;
		Activity activity = Activity::Hot;
		std::vector<Vec3> path;  // waypoints to `target` (the last one); empty without a target
		int leg = 0;             // index of the waypoint being flown to
		double cruiseStart = 0;  // s, when spooling began
		float cruiseV = 0;       // m/s while cruising
		std::vector<float> lock;      // per module: laser lock or railgun charge built on lockTarget, s
		std::vector<int> lockTarget;  // per module, the ship being locked
		double lastCombat = -1e9;     // s, last shot fired or taken
		ModuleType targetModule = ModuleType::Count;  // what railguns and lasers aim at
		int nukes = 0;                // loaded nuclear warheads
		bool evade = true;            // the ship's evasion setting
		bool evading = false;         // jinking this tick
		double hitAt = -1e9;          // s, last time something hit it
		double shieldHitAt = -1e9;    // s, last shot the shield took
		// Economy
		long long cargo[kResourceCount] = {0, 0};
		long long pool[kResourceCount] = {0, 0};
		float mass = 0;          // kg, design mass plus cargo and pool
		b3Matrix3 inertia{};     // about the current centre of mass
		float turnScale = 1;     // design's largest moment of inertia over the current one
		EconTask task = EconTask::None;
		int want = -1;           // resource a harvest is after (-1: any)
		SourceRef source;
		int from = -1, to = -1;  // ferry depots
		int dock = -1;           // depot heading to or docked at
		uint8_t phase = 0;       // 0: going to the source (or `from`), 1: going to unload
		// Sensors
		int emcon = 1;
		bool jamming = false;
	};
	void impacts();
	void rockHit(int ship, const PhysicsWorld::Hit& h, bool shipIsA);
	void setCourse(int i, const Vec3& target, float speed = 0);
	void attackCourse(int i, const BodyState& st, int target);  // sets target and plans the path
	bool hideCourse(int i, const BodyState& st);  // battle_flight.cpp
	static void clearCourseOrders(Ship& s) { s.scriptApproach = -1; s.flyPast = false; s.hiding = false; s.orbiting = -1; }
	// Circling and bringing guns to bear (battle_flight.cpp).
	bool foeState(int i, int foe, Vec3& p, b3Vec3& v) const;  // where ship `i` believes `foe` is now
	bool orbitCourse(int i, const BodyState& st, float aSide, b3Vec3& desiredV);
	b3Vec3 gunBearing(int i, b3Vec3 toFoe, float range) const;
	float orbitStandoff(int i, int target) const;
	const Vec3& aimPoint(const Ship& s) const { return s.path.empty() ? s.target : s.path[s.leg]; }
	bool finalLeg(const Ship& s) const { return s.path.empty() || s.leg + 1 >= (int)s.path.size(); }
	double pathLeft(const Ship& s, const Vec3& from) const;  // m along the path to the target
	int addShip(int hull, int side, const BodyState& st);   // create one ship (setup and the build queue)
	void classifyActivity(const std::vector<BodyState>& center, const std::vector<char>& alive);  // battle_activity.cpp
	uint64_t sensePasses_ = 0;
	std::vector<uint8_t> prevDetect_;  // last pass's ownDetect_, kept for warm ships between sweeps
	std::vector<float> prevError_;
	void production();   // battle_production.cpp: once a second, with the economy
	void spawnBuilt();   // before a sensor pass: finished ships join the battle
	struct Spawn {
		int yard, hull;
	};
	std::vector<Spawn> spawns_;
	void setupMap(const MapDef& map);
	void economy();
	void econTask(int i, const std::vector<Vec3>& pos);
	void gather(int i, const Vec3& p);
	bool pickSource(int i, const Vec3& p);
	bool sourceHas(const SourceRef& src, int want) const;
	Vec3 sourceStation(int i, const SourceRef& src, const Vec3& p) const;
	int pickDepot(int i, const Vec3& p, int exclude) const;
	void updateMass(int i);
	void addSalvage(int ship, const std::vector<uint32_t>& sections);
	std::vector<Salvage> salvage_;
	std::vector<std::array<long long, kResourceCount>> reserve_;  // per asteroid
	Navigator nav_;
	std::vector<NebulaDef> nebulae_;
	std::vector<RelayDef> relays_;
	std::vector<int> relayHolder_;  // per relay: the ship holding it, -1 none
	std::vector<BodyHandle> asteroidBodies_;
	void cruise(int i, const BodyState& st);  // updates the cruise drive's state
	float flightSpeedCap(const Ship& s) const;
	struct FlightCaps {  // what a ship's drive can do this tick (battle_flight.cpp)
		float aFwd, aBack, aSide;  // m/s²: main engines (and torch), reversed, sideways
		float tFlip;               // s to turn end for end
		float stopSpeed(float d) const;  // fastest closing speed it can still stop from within d m
	};
	b3Vec3 avoidance(int i, const BodyState& st, b3Vec3 desiredV, const FlightCaps& caps) const;
	std::vector<BodyState> steerState_;  // per ship, centre-of-mass state at the start of the tick
	int shipOfBody(BodyHandle body) const;
	bool ramAim(int i, const BodyState& st, b3Vec3& desiredV, b3Vec3& faceDir) const;
	void sense();
	bool occluded(const Vec3& a, const Vec3& b) const;
	void runScripts();
	void steer(Ship& s);
	void activateDebris();
	void fireControl();
	void advanceProjectiles();
	void sustain();  // shield regeneration and out-of-combat restocking
	void advanceMissiles();
	// battle_evasion.cpp. `incoming`: a missile or slug, not just a lidar on us or stray fire.
	bool evasion(int i, const BodyState& st, b3Vec3& jink, bool& incoming);
	void launch(int i, int m, int target, bool nuclear, const BodyState& origin, const BodyState& center);
	void detonate(Missile& mi, const Vec3& at, int contact);
	bool damageShip(int j, const HitReport& h);  // after a blast: kill bookkeeping
	int nearestMissile(int ship, const Vec3& from, double range) const;  // enemy, known to `ship`
	// Whether ship `observer`'s own sensors pick up a small object (length m, heat W) at `p`, and
	// whether `ship`, its group or its fleet does.
	bool seesPoint(int observer, const Vec3& p, double length, double heat) const;
	bool pointSensed(int ship, const Vec3& p, double length, double heat) const;
	void senseMissiles(const std::vector<char>& alive);
	std::vector<Missile> missiles_;
	// Shield, then hull, for shot `shot` reaching ship `j` along the hull-space ray (o, d).
	// Records the kill for break-up and returns the hull report (empty if the shield stopped it).
	HitReport applyHit(int j, b3Vec3 o, b3Vec3 d, const Shot& shot, bool& stopped);
	void splash(const Vec3& at, const Projectile& p, int direct);
	void fireBeam(int i, int m, int target, const Vec3& muzzle, b3Vec3 d, const std::vector<BodyState>& origin);
	b3Vec3 Jitter(b3Vec3 aim, float spread);
	Vec3 modulePoint(int j, ModuleType type, const Vec3& from, const BodyState& o) const;
	void breakUp(int ship);
	// Wrecks (battle_wrecks.cpp, docs/wrecks.md).
	void settleKills();          // each ship in killed_: becomes a derelict or breaks up
	void makeDerelict(int ship);
	void crewPass();             // every tick: casualties from damage; crewless ships are disabled
	void gPass();                // every tick: casualties from burning harder than the crew can take
	void survivorPass();         // every economy pass: survivors on derelicts die off
	bool breaksUp(int ship) const;
	void endJob(int ship);          // cancel the ship's job and drop its tow
	void releaseTow(int ship);      // drop any tow line this ship is on, either end
	void wreckJobs();               // every economy pass: jobs, yards, automatic repairs
	void jobStep(int ship);
	void yardStep(int ship);
	void towForces();               // every tick: the tow lines pull
	float repair(int by, int target, float budget);  // HP repaired, paid for in metal
	void revive(int ship, int side);
	void claim(int ship, int side);  // a boarded derelict changes hands
	int takeCrew(int from, int to, int count);       // survivors off a derelict: reserve or prisoners
	bool startJob(int ship, Job job, int target);
	double random(double lo, double hi);

	std::vector<std::vector<uint16_t>> sectionShapes_;  // per hull: one wreck shape per hull box
	std::vector<b3Vec3> shapeHalf_;                      // per catalogue shape
	std::vector<b3HullData*> wreckShapes_;               // owned
	int rockShapes_ = 0;
	std::vector<Projectile> projectiles_;
	std::vector<BattleEvent> events_;
	std::vector<int> killed_;
	Totals totals_;
	uint64_t rng_ = 0;
	std::unique_ptr<ScriptHost> scripts_;
	std::vector<ScriptMessage> scriptMessages_;
	std::vector<Track> tracks_[2];
	std::vector<std::vector<Track>> localTracks_;  // per ship: what its own sensors saw
	std::vector<uint8_t> ownDetect_;  // [i * n + j]: bands ship i's own sensors saw ship j in, last pass
	std::vector<float> ownError_;     // [i * n + j]: m, error of that detection
	std::vector<uint8_t> gravDetect_;  // [i * n + j]: grav detections, kept between grav passes
	std::vector<float> gravError_;
	double nextGrav_ = 0;
	std::vector<char> jamHit_;   // per ship: inside an active enemy jammer's range (uplink, own radar)
	std::vector<char> jamCover_; // per ship: inside an active friendly jammer's range (screened from radar)
	double linkScale(int u, int v, const Vec3& pu, const Vec3& pv) const;  // nebula and jamming
	std::vector<char> linked_;
	std::vector<int> group_;  // proximity group per ship: its lowest ship index; -1 wrecked
	std::vector<int> uplinkParent_;
	std::vector<double> linkDist_;  // m along the relay path from the mothership
	struct PendingOrder {
		double at;
		int ship;
		std::function<void()> apply;
	};
	std::vector<PendingOrder> orders_;  // in the order sent
	void deliverOrders();
	int mothership_[2] = {-1, -1};
	double takeoverUntil_[2] = {0, 0};
	bool defeated_[2] = {false, false};
	bool uplinkStarted_ = false;
	void updateUplink(const std::vector<BodyState>& center, const std::vector<char>& alive);
	void formGroups(const std::vector<BodyState>& center, const std::vector<char>& alive);
	std::vector<Occluder> occluders_;
	int lastScriptCost_ = 0;

	Settings settings_;
	std::vector<HullDef> hulls_;
	std::vector<Ship> ships_;
	std::vector<b3HullData*> debrisShapes_;
	std::unique_ptr<PhysicsWorld> world_;
	std::unique_ptr<DebrisCatalogue> debris_;
	uint64_t tick_ = 0;
	double lastStepMs_ = 0;
	std::vector<uint32_t> scratch_;
};

}  // namespace usg
