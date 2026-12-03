// Unit scripting: Luau scripts decide what each ship does. Tracks in, orders out.
//
// Each script is a Luau file that defines `function think(me, world)`. The battle calls it a few
// times a second for every ship using that script. `me` describes the ship (and carries a
// `memory` table that persists between calls); `world` lists the tracks the ship's side holds
// and its friends. The script answers by calling order functions: move, stop, attack, hold_fire,
// fire_at_will, run_cold, emcon, jam, ram, harvest, unload, ferry, repair, recrew, rescue, tow,
// refurbish, recycle, log. `world.wrecks` lists the derelicts (docs/wrecks.md).
//
// Sandboxed: no os, io or require; math.random is replaced by a seeded generator; every call has
// an instruction budget (counted at Luau's interrupt points, so it is deterministic). A script
// that errors or runs over budget is skipped until its next turn and the error is reported.
// Scripts can be replaced while the battle runs (hot reload); unit memory survives the swap.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct lua_State;

namespace usg {

struct ScriptOrders {
	bool move = false, stop = false;
	double target[3] = {0, 0, 0};
	float speed = 0;        // m/s cap for the move, 0 automatic
	int attack = -1;        // ship index, -1 to leave fire control alone
	int fire = -1;          // -1 unchanged, 0 hold fire, 1 fire at will
	int cold = -1;          // -1 unchanged, 0 run hot, 1 run cold
	int emcon = -1;         // -1 unchanged, else 0..3
	int jam = -1;           // -1 unchanged, 0 jammer off, 1 on
	float gLimit = -1;      // -1 unchanged; else burns kept to this many times the crew's g tolerance
	int ram = -1;           // ship index to ram
	int approach = -1;      // ship index to close on (an attack run, flying past when long)
	bool hide = false;      // get behind the nearest rock from the nearest enemy
	int orbit = -1;         // ship index to circle, guns on it
	float orbitRadius = 0;  // m, 0: 70% of gun range
	int harvest = -2;       // -2 no order, -1 anything, 0 gas, 1 metal
	bool unload = false;
	int ferryFrom = -1, ferryTo = -1;
	// Weapons (docs/weapons.md).
	int evade = -1;          // -1 unchanged, 0 off, 1 on
	int targetModule = -2;   // -2 unchanged, -1 the centre, else a ModuleType
	bool loadNuke = false;
	int launchNuke = -1;     // ship index to fire a loaded nuke at
	// Wreck jobs (docs/wrecks.md): 0 none, then Battle's Job order (repair, recrew, rescue, tow,
	// refurbish, recycle). `wreckYard` -1: the nearest yard; `towTo` for a tow.
	int wreckJob = 0, wreckTarget = -1, wreckYard = -1;
	double towTo[3] = {0, 0, 0};
	std::vector<std::string> logs;
};

struct ScriptTrack {  // what a side knows about one ship
	int id;
	int side;
	const char* role;
	double pos[3];
	float vel[3];
	double dist;     // from the thinking ship, m
	float length;    // m
	float health;    // 0..1 structure, own side only (-1 when unknown)
	float age = 0;   // s since last detected (enemy tracks)
	float error = 0; // m, how far off the position may be (enemy tracks)
	bool fresh = true;  // detected on the latest sensor pass
	int bands = 0;   // 1 visual, 2 thermal, 3 both
	int crew = -1;   // aboard (survivors on a derelict); -1 not shown (enemy ships)
};

struct ScriptThreat {  // something coming at the thinking ship
	const char* kind;  // "missile", "slug" or "laser" (an enemy lidar painting us)
	bool nuclear;
	double pos[3];
	float vel[3];
	double dist, eta, miss;  // m now; s to closest approach; m it would pass from our centre
};

struct ScriptSelf {
	int id, side;
	const char* role;
	const char* name;
	double pos[3];
	float vel[3], fwd[3];
	float structure, structureMax, health;
	float accel, accelMax, turnShare;
	float g = 0, gTolerance = 0, gLimit = 1;  // g now, crew tolerance (0: unmanned), autopilot limit
	float sensorRange, gunRange, cruiseSpeed, length;
	float fightRange = 0;  // m, where most of the aimed guns reach (gunRange is the longest, missiles included)
	int guns;
	bool hasOrder;  // the player gave a move order that is still active
	bool fireAtWill;
	bool cold;
	int emcon = 1;
	bool jamming = false;
	float radarRange = 0, lidarRange = 0, gravRange = 0, jamRange = 0;
	int ram = -1;   // ship being rammed, -1 none
	int cruise = 0;      // 0 off, 1 spooling the cruise drive, 2 cruising
	bool linked = true;  // on the uplink chain: sees what the fleet sees, takes player orders
	// Economy: tonnes in the holds and depots, capacities, and the economy task.
	double cargoGas = 0, cargoMetal = 0, holdCapacity = 0;
	double poolGas = 0, poolMetal = 0, depotCapacity = 0;
	const char* task = "none";
	// Weapons and defences (docs/weapons.md). Ammo is -1 when unlimited.
	float shield = 0, shieldMax = 0;
	float ammoEnergy = -1, ammoKinetic = -1, ammoMissile = -1;
	bool lifeSupport = true, evade = true, evading = false, inCombat = false;
	int nukes = 0;
	const std::vector<ScriptThreat>* threats = nullptr;
	// Wrecks: crew aboard and complement, spare crew and berths, repair bay rate, current job.
	int crew = 0, crewMax = 0, reserve = 0, berths = 0;
	float repairRate = 0;
	const char* job = "none";
	double time;
	uint64_t tick;
};

class ScriptHost {
public:
	explicit ScriptHost(uint64_t seed, int budget = 20000);
	~ScriptHost();
	ScriptHost(const ScriptHost&) = delete;
	ScriptHost& operator=(const ScriptHost&) = delete;

	// Compile and load (or replace) a script. Returns its id, or -1 with `error` filled.
	int load(const std::string& name, const std::string& source, std::string& error);
	int find(const std::string& name) const;
	const std::string& name(int script) const { return scripts_[script].name; }
	int count() const { return (int)scripts_.size(); }

	// Run `think` for one unit. `memorySlot` identifies the unit's persistent memory table.
	// Returns false (with `error`) if the script failed or ran out of budget.
	bool think(int script, int memorySlot, const ScriptSelf& me, const std::vector<ScriptTrack>& tracks,
			   const std::vector<ScriptTrack>& friends, ScriptOrders& out, std::string& error,
			   const std::vector<ScriptTrack>* wrecks = nullptr);

	int budget() const { return budget_; }
	int lastCost() const { return used_; }  // interrupt counts used by the last think

private:
	struct Script {
		std::string name;
		int fnRef = -1;  // registry ref to `think`
	};
	static void Interrupt(lua_State* L, int gc);
	static ScriptHost* From(lua_State* L);
	friend struct ScriptApi;

	lua_State* L_ = nullptr;
	std::vector<Script> scripts_;
	std::vector<int> memoryRefs_;  // per memory slot, registry ref or -1
	int budget_;
	int used_ = 0;
	bool overBudget_ = false;
	uint64_t rng_;
	ScriptOrders* current_ = nullptr;
	int units_ = 0;  // number of valid ids for attack()
};

}  // namespace usg
