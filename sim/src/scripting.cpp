#include <algorithm>
#include "usg/scripting.h"

#include <cstdlib>
#include <cstring>

#include "lua.h"
#include "luacode.h"
#include "lualib.h"
#include "usg/ship_design.h"

namespace usg {

struct ScriptApi {
	static ScriptOrders& Orders(lua_State* L) {
		ScriptHost* h = ScriptHost::From(L);
		if (!h->current_) luaL_error(L, "orders can only be given inside think()");
		return *h->current_;
	}
	static int Move(lua_State* L) {
		ScriptOrders& o = Orders(L);
		o.move = true;
		o.stop = false;
		o.approach = -1;
		o.orbit = -1;
		o.hide = false;
		for (int k = 0; k < 3; ++k) o.target[k] = luaL_checknumber(L, k + 1);
		o.speed = (float)luaL_optnumber(L, 4, 0.0);  // optional speed cap, m/s
		return 0;
	}
	static int Stop(lua_State* L) {
		ScriptOrders& o = Orders(L);
		o.stop = true;
		o.move = false;
		o.approach = -1;
		o.orbit = -1;
		o.hide = false;
		return 0;
	}
	static int Attack(lua_State* L) {
		ScriptOrders& o = Orders(L);
		int id = luaL_checkinteger(L, 1);
		if (id < 0 || id >= ScriptHost::From(L)->units_) luaL_error(L, "attack: no ship %d", id);
		o.attack = id;
		return 0;
	}
	static int Ram(lua_State* L) {
		ScriptOrders& o = Orders(L);
		int id = luaL_checkinteger(L, 1);
		if (id < 0 || id >= ScriptHost::From(L)->units_) luaL_error(L, "ram: no ship %d", id);
		o.ram = id;
		return 0;
	}
	static int Approach(lua_State* L) {
		ScriptOrders& o = Orders(L);
		int id = luaL_checkinteger(L, 1);
		if (id < 0 || id >= ScriptHost::From(L)->units_) luaL_error(L, "approach: no ship %d", id);
		o.approach = id;
		o.orbit = -1;
		o.move = o.stop = o.hide = false;
		return 0;
	}
	static int Orbit(lua_State* L) {
		ScriptOrders& o = Orders(L);
		int id = luaL_checkinteger(L, 1);
		if (id < 0 || id >= ScriptHost::From(L)->units_) luaL_error(L, "orbit: no ship %d", id);
		o.orbit = id;
		o.orbitRadius = (float)luaL_optnumber(L, 2, 0.0);
		o.approach = -1;
		o.move = o.stop = o.hide = false;
		return 0;
	}
	static int Hide(lua_State* L) {
		ScriptOrders& o = Orders(L);
		o.hide = true;
		o.move = o.stop = false;
		o.approach = -1;
		o.orbit = -1;
		return 0;
	}
	static int HoldFire(lua_State* L) {
		Orders(L).fire = 0;
		return 0;
	}
	static int FireAtWill(lua_State* L) {
		Orders(L).fire = 1;
		return 0;
	}
	static int GLimit(lua_State* L) {
		float k = (float)luaL_checknumber(L, 1);
		if (!(k > 0)) luaL_error(L, "g_limit: needs a positive share of the crew's tolerance");
		Orders(L).gLimit = k;
		return 0;
	}
	static int RunCold(lua_State* L) {
		Orders(L).cold = lua_isnoneornil(L, 1) || lua_toboolean(L, 1) ? 1 : 0;
		return 0;
	}
	static int Emcon(lua_State* L) {
		Orders(L).emcon = std::clamp((int)luaL_checknumber(L, 1), 0, 3);
		return 0;
	}
	static int Jam(lua_State* L) {
		Orders(L).jam = lua_isnoneornil(L, 1) || lua_toboolean(L, 1) ? 1 : 0;
		return 0;
	}
	static int Harvest(lua_State* L) {
		ScriptOrders& o = Orders(L);
		if (lua_isnoneornil(L, 1)) {
			o.harvest = -1;
			return 0;
		}
		std::string kind = luaL_checkstring(L, 1);
		if (kind == "gas") o.harvest = 0;
		else if (kind == "metal") o.harvest = 1;
		else if (kind == "any") o.harvest = -1;
		else luaL_error(L, "harvest: kind must be \"gas\", \"metal\" or \"any\"");
		return 0;
	}
	static int Unload(lua_State* L) {
		Orders(L).unload = true;
		return 0;
	}
	static int Ferry(lua_State* L) {
		ScriptOrders& o = Orders(L);
		int a = luaL_checkinteger(L, 1), b = luaL_checkinteger(L, 2);
		int n = ScriptHost::From(L)->units_;
		if (a < 0 || a >= n || b < 0 || b >= n) luaL_error(L, "ferry: no ship %d or %d", a, b);
		o.ferryFrom = a;
		o.ferryTo = b;
		return 0;
	}
	static int Evade(lua_State* L) {
		Orders(L).evade = lua_isnoneornil(L, 1) || lua_toboolean(L, 1) ? 1 : 0;
		return 0;
	}
	static int TargetModule(lua_State* L) {
		ScriptOrders& o = Orders(L);
		if (lua_isnoneornil(L, 1)) {
			o.targetModule = -1;
			return 0;
		}
		std::string kind = luaL_checkstring(L, 1);
		for (int t = 0; t < (int)ModuleType::Count; ++t)
			if (kind == ModuleTypeName((ModuleType)t)) {
				o.targetModule = t;
				return 0;
			}
		luaL_error(L, "target_module: no module type \"%s\"", kind.c_str());
		return 0;
	}
	static int LoadNuke(lua_State* L) {
		Orders(L).loadNuke = true;
		return 0;
	}
	static int LaunchNuke(lua_State* L) {
		ScriptOrders& o = Orders(L);
		int id = luaL_checkinteger(L, 1);
		if (id < 0 || id >= ScriptHost::From(L)->units_) luaL_error(L, "launch_nuke: no ship %d", id);
		o.launchNuke = id;
		return 0;
	}
	// repair(id), recrew(id), rescue(id), refurbish(id [, yard]), recycle(id [, yard]), tow(id, x, y, z)
	static int WreckJob(lua_State* L, int job, const char* what) {
		ScriptOrders& o = Orders(L);
		int id = luaL_checkinteger(L, 1);
		if (id < 0 || id >= ScriptHost::From(L)->units_) luaL_error(L, "%s: no ship %d", what, id);
		o.wreckJob = job;
		o.wreckTarget = id;
		o.wreckYard = -1;
		if ((job == 5 || job == 6) && !lua_isnoneornil(L, 2)) o.wreckYard = luaL_checkinteger(L, 2);
		if (job == 4)
			for (int k = 0; k < 3; ++k) o.towTo[k] = luaL_checknumber(L, k + 2);
		return 0;
	}
	static int Repair(lua_State* L) { return WreckJob(L, 1, "repair"); }
	static int Recrew(lua_State* L) { return WreckJob(L, 2, "recrew"); }
	static int Rescue(lua_State* L) { return WreckJob(L, 3, "rescue"); }
	static int Tow(lua_State* L) { return WreckJob(L, 4, "tow"); }
	static int Refurbish(lua_State* L) { return WreckJob(L, 5, "refurbish"); }
	static int Recycle(lua_State* L) { return WreckJob(L, 6, "recycle"); }
	static int Log(lua_State* L) {
		ScriptOrders& o = Orders(L);
		std::string line;
		int n = lua_gettop(L);
		for (int i = 1; i <= n; ++i) {
			size_t len;
			const char* s = luaL_tolstring(L, i, &len);
			if (i > 1) line += " ";
			line.append(s, len);
			lua_pop(L, 1);
		}
		if (o.logs.size() < 8) o.logs.push_back(line.substr(0, 200));
		return 0;
	}
	// Deterministic replacement for math.random (same contract: (), (m), (m, n)).
	static int Random(lua_State* L) {
		ScriptHost* h = ScriptHost::From(L);
		uint64_t z = (h->rng_ += 0x9e3779b97f4a7c15ull);
		z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
		z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
		z ^= z >> 31;
		double u = (double)(z >> 11) * (1.0 / 9007199254740992.0);
		int n = lua_gettop(L);
		if (n == 0) {
			lua_pushnumber(L, u);
			return 1;
		}
		int lo = n == 1 ? 1 : luaL_checkinteger(L, 1), hi = luaL_checkinteger(L, n == 1 ? 1 : 2);
		if (lo > hi) luaL_error(L, "random: empty interval");
		lua_pushinteger(L, lo + (int)(u * ((double)hi - lo + 1)));
		return 1;
	}
};

namespace {

void SetNum(lua_State* L, const char* k, double v) {
	lua_pushnumber(L, v);
	lua_setfield(L, -2, k);
}
void SetStr(lua_State* L, const char* k, const char* v) {
	lua_pushstring(L, v);
	lua_setfield(L, -2, k);
}
void SetBool(lua_State* L, const char* k, bool v) {
	lua_pushboolean(L, v);
	lua_setfield(L, -2, k);
}

void PushTracks(lua_State* L, const std::vector<ScriptTrack>& tracks) {
	lua_createtable(L, (int)tracks.size(), 0);
	for (size_t i = 0; i < tracks.size(); ++i) {
		const ScriptTrack& t = tracks[i];
		lua_createtable(L, 0, 16);
		SetNum(L, "id", t.id);
		SetNum(L, "side", t.side);
		SetStr(L, "role", t.role);
		SetNum(L, "x", t.pos[0]);
		SetNum(L, "y", t.pos[1]);
		SetNum(L, "z", t.pos[2]);
		SetNum(L, "vx", t.vel[0]);
		SetNum(L, "vy", t.vel[1]);
		SetNum(L, "vz", t.vel[2]);
		SetNum(L, "dist", t.dist);
		SetNum(L, "length", t.length);
		if (t.health >= 0) SetNum(L, "health", t.health);
		SetNum(L, "age", t.age);
		SetBool(L, "fresh", t.fresh);
		SetNum(L, "bands", t.bands);
		SetNum(L, "error", t.error);
		if (t.crew >= 0) SetNum(L, "crew", t.crew);
		lua_rawseti(L, -2, (int)i + 1);
	}
}

}  // namespace

ScriptHost* ScriptHost::From(lua_State* L) { return static_cast<ScriptHost*>(lua_callbacks(L)->userdata); }

void ScriptHost::Interrupt(lua_State* L, int gc) {
	if (gc >= 0) return;  // GC steps don't count
	ScriptHost* h = From(L);
	if (++h->used_ > h->budget_ && !h->overBudget_) {
		h->overBudget_ = true;
		luaL_error(L, "instruction budget exceeded (%d)", h->budget_);
	}
}

ScriptHost::ScriptHost(uint64_t seed, int budget) : budget_(budget), rng_(seed) {
	L_ = luaL_newstate();
	lua_callbacks(L_)->userdata = this;
	luaL_openlibs(L_);
	// Nothing that reaches outside the battle or reads the clock.
	for (const char* lib : {"os", "debug", "require"}) {
		lua_pushnil(L_);
		lua_setglobal(L_, lib);
	}
	lua_getglobal(L_, "math");
	lua_pushcfunction(L_, ScriptApi::Random, "random");
	lua_setfield(L_, -2, "random");
	lua_pushnil(L_);
	lua_setfield(L_, -2, "randomseed");
	lua_pop(L_, 1);
	const luaL_Reg api[] = {{"move", ScriptApi::Move},         {"stop", ScriptApi::Stop},
							{"attack", ScriptApi::Attack},     {"hold_fire", ScriptApi::HoldFire},
							{"fire_at_will", ScriptApi::FireAtWill}, {"run_cold", ScriptApi::RunCold}, {"emcon", ScriptApi::Emcon}, {"jam", ScriptApi::Jam}, {"ram", ScriptApi::Ram},
							{"approach", ScriptApi::Approach}, {"orbit", ScriptApi::Orbit}, {"hide", ScriptApi::Hide},
							{"g_limit", ScriptApi::GLimit},
							{"harvest", ScriptApi::Harvest}, {"unload", ScriptApi::Unload}, {"ferry", ScriptApi::Ferry},
							{"evade", ScriptApi::Evade}, {"target_module", ScriptApi::TargetModule},
							{"load_nuke", ScriptApi::LoadNuke}, {"launch_nuke", ScriptApi::LaunchNuke},
							{"repair", ScriptApi::Repair}, {"recrew", ScriptApi::Recrew}, {"rescue", ScriptApi::Rescue},
							{"tow", ScriptApi::Tow}, {"refurbish", ScriptApi::Refurbish}, {"recycle", ScriptApi::Recycle},
							{"log", ScriptApi::Log}};
	for (const luaL_Reg& r : api) {
		lua_pushcfunction(L_, r.func, r.name);
		lua_setglobal(L_, r.name);
	}
	luaL_sandbox(L_);
	lua_callbacks(L_)->interrupt = Interrupt;
}

ScriptHost::~ScriptHost() { lua_close(L_); }

int ScriptHost::find(const std::string& name) const {
	for (size_t i = 0; i < scripts_.size(); ++i)
		if (scripts_[i].name == name) return (int)i;
	return -1;
}

int ScriptHost::load(const std::string& name, const std::string& source, std::string& error) {
	size_t size = 0;
	lua_CompileOptions opts{};
	opts.optimizationLevel = 1;
	char* bytecode = luau_compile(source.data(), source.size(), &opts, &size);
	lua_State* T = lua_newthread(L_);
	luaL_sandboxthread(T);
	std::string chunk = "=" + name;
	int rc = luau_load(T, chunk.c_str(), bytecode, size, 0);
	std::free(bytecode);
	int id = -1;
	if (rc != 0) {
		error = lua_tostring(T, -1);
	} else {
		used_ = 0;
		overBudget_ = false;
		ScriptOrders scratch;  // a script must not give orders at load time; ignore if it does
		current_ = &scratch;
		rc = lua_pcall(T, 0, 0, 0);
		current_ = nullptr;
		if (rc != 0) {
			error = lua_tostring(T, -1);
		} else {
			lua_getglobal(T, "think");
			if (!lua_isfunction(T, -1)) {
				error = name + ": script must define function think(me, world)";
			} else {
				int ref = lua_ref(T, -1);
				id = find(name);
				if (id < 0) {
					id = (int)scripts_.size();
					scripts_.push_back(Script{name, -1});
				}
				if (scripts_[id].fnRef >= 0) lua_unref(L_, scripts_[id].fnRef);
				scripts_[id].fnRef = ref;
			}
		}
	}
	lua_settop(L_, 0);  // drops the thread; `think` lives on through its registry ref
	return id;
}

bool ScriptHost::think(int script, int slot, const ScriptSelf& me, const std::vector<ScriptTrack>& tracks,
					   const std::vector<ScriptTrack>& friends, ScriptOrders& out, std::string& error,
					   const std::vector<ScriptTrack>* wrecks) {
	if (script < 0 || script >= (int)scripts_.size() || scripts_[script].fnRef < 0) {
		error = "no such script";
		return false;
	}
	if ((int)memoryRefs_.size() <= slot) memoryRefs_.resize(slot + 1, -1);
	if (memoryRefs_[slot] < 0) {
		lua_createtable(L_, 0, 0);
		memoryRefs_[slot] = lua_ref(L_, -1);
		lua_pop(L_, 1);
	}
	units_ = std::max(units_, (int)(tracks.size() + friends.size()));
	for (const ScriptTrack& t : tracks) units_ = std::max(units_, t.id + 1);
	for (const ScriptTrack& t : friends) units_ = std::max(units_, t.id + 1);
	if (wrecks)
		for (const ScriptTrack& t : *wrecks) units_ = std::max(units_, t.id + 1);
	units_ = std::max(units_, me.id + 1);

	lua_getref(L_, scripts_[script].fnRef);
	lua_createtable(L_, 0, 32);
	SetNum(L_, "id", me.id);
	SetNum(L_, "side", me.side);
	SetStr(L_, "role", me.role);
	SetStr(L_, "name", me.name);
	SetNum(L_, "x", me.pos[0]);
	SetNum(L_, "y", me.pos[1]);
	SetNum(L_, "z", me.pos[2]);
	SetNum(L_, "vx", me.vel[0]);
	SetNum(L_, "vy", me.vel[1]);
	SetNum(L_, "vz", me.vel[2]);
	SetNum(L_, "fx", me.fwd[0]);
	SetNum(L_, "fy", me.fwd[1]);
	SetNum(L_, "fz", me.fwd[2]);
	SetNum(L_, "structure", me.structure);
	SetNum(L_, "structure_max", me.structureMax);
	SetNum(L_, "health", me.health);
	SetNum(L_, "accel", me.accel);
	SetNum(L_, "accel_max", me.accelMax);
	SetNum(L_, "g", me.g);
	SetNum(L_, "g_tolerance", me.gTolerance);
	SetNum(L_, "g_limit", me.gLimit);
	SetNum(L_, "turn", me.turnShare);
	SetNum(L_, "sensor_range", me.sensorRange);
	SetNum(L_, "gun_range", me.gunRange);
	SetNum(L_, "fight_range", me.fightRange);
	SetNum(L_, "cruise_speed", me.cruiseSpeed);
	SetNum(L_, "length", me.length);
	SetNum(L_, "guns", me.guns);
	SetBool(L_, "has_order", me.hasOrder);
	SetBool(L_, "fire_at_will", me.fireAtWill);
	SetBool(L_, "cold", me.cold);
	SetNum(L_, "emcon", me.emcon);
	SetBool(L_, "jamming", me.jamming);
	SetNum(L_, "radar_range", me.radarRange);
	SetNum(L_, "lidar_range", me.lidarRange);
	SetNum(L_, "grav_range", me.gravRange);
	SetNum(L_, "jam_range", me.jamRange);
	SetNum(L_, "ram", me.ram);
	SetBool(L_, "linked", me.linked);
	SetNum(L_, "cruise", me.cruise);
	SetNum(L_, "time", me.time);
	SetNum(L_, "tick", (double)me.tick);
	SetNum(L_, "cargo_gas", me.cargoGas);
	SetNum(L_, "cargo_metal", me.cargoMetal);
	SetNum(L_, "hold_capacity", me.holdCapacity);
	SetNum(L_, "pool_gas", me.poolGas);
	SetNum(L_, "pool_metal", me.poolMetal);
	SetNum(L_, "depot_capacity", me.depotCapacity);
	SetStr(L_, "task", me.task);
	SetNum(L_, "shield", me.shield);
	SetNum(L_, "shield_max", me.shieldMax);
	SetNum(L_, "ammo_energy", me.ammoEnergy);
	SetNum(L_, "ammo_kinetic", me.ammoKinetic);
	SetNum(L_, "ammo_missile", me.ammoMissile);
	SetBool(L_, "life_support", me.lifeSupport);
	SetBool(L_, "evade", me.evade);
	SetBool(L_, "evading", me.evading);
	SetBool(L_, "in_combat", me.inCombat);
	SetNum(L_, "nukes", me.nukes);
	SetNum(L_, "crew", me.crew);
	SetNum(L_, "crew_max", me.crewMax);
	SetNum(L_, "reserve", me.reserve);
	SetNum(L_, "berths", me.berths);
	SetNum(L_, "repair_rate", me.repairRate);
	SetStr(L_, "job", me.job);
	lua_getref(L_, memoryRefs_[slot]);
	lua_setfield(L_, -2, "memory");

	lua_createtable(L_, 0, 2);
	PushTracks(L_, tracks);
	lua_setfield(L_, -2, "tracks");
	PushTracks(L_, friends);
	lua_setfield(L_, -2, "friends");
	const size_t nt = me.threats ? me.threats->size() : 0;
	lua_createtable(L_, (int)nt, 0);
	for (size_t k = 0; k < nt; ++k) {
		const ScriptThreat& t = (*me.threats)[k];
		lua_createtable(L_, 0, 12);
		SetStr(L_, "kind", t.kind);
		SetBool(L_, "nuclear", t.nuclear);
		SetNum(L_, "x", t.pos[0]);
		SetNum(L_, "y", t.pos[1]);
		SetNum(L_, "z", t.pos[2]);
		SetNum(L_, "vx", t.vel[0]);
		SetNum(L_, "vy", t.vel[1]);
		SetNum(L_, "vz", t.vel[2]);
		SetNum(L_, "dist", t.dist);
		SetNum(L_, "eta", t.eta);
		SetNum(L_, "miss", t.miss);
		lua_rawseti(L_, -2, (int)k + 1);
	}
	lua_setfield(L_, -2, "threats");
	PushTracks(L_, wrecks ? *wrecks : std::vector<ScriptTrack>{});
	lua_setfield(L_, -2, "wrecks");

	used_ = 0;
	overBudget_ = false;
	current_ = &out;
	int rc = lua_pcall(L_, 2, 0, 0);
	current_ = nullptr;
	bool ok = rc == 0;
	if (!ok) {
		const char* msg = lua_tostring(L_, -1);
		error = msg ? msg : "error";
		out = ScriptOrders{};  // a failed turn gives no orders
	}
	lua_settop(L_, 0);
	return ok;
}

}  // namespace usg
