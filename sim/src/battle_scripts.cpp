// Battle side of unit scripting: what a script sees, and applying the orders it gives.
//
// A ship's tracks come from sensors (battle_sensors.cpp): its own, plus the whole fleet's while it
// is on the uplink chain. Enemy positions are what was last detected, dead-reckoned to now, with
// `fresh`, `age` and `bands` so scripts can tell.
#include <algorithm>
#include <cmath>

#include "usg/battle.h"

namespace usg {

bool Battle::loadScript(const std::string& name, const std::string& source, std::string& error) {
	return scripts_->load(name, source, error) >= 0;
}

bool Battle::setShipScript(int ship, const std::string& name) {
	if (ship < 0 || ship >= (int)ships_.size()) return false;
	if (name.empty()) {
		ships_[ship].script = -1;
		return true;
	}
	int id = scripts_->find(name);
	if (id < 0) return false;
	ships_[ship].script = id;
	return true;
}

std::string Battle::shipScript(int ship) const {
	int id = ships_[ship].script;
	return id >= 0 ? scripts_->name(id) : std::string();
}

void Battle::runScripts() {
	const int n = (int)ships_.size();
	const int every = std::max(1, settings_.thinkEvery);
	// Hot ships think every `every` ticks; warm and cold ones once a second (staggered by ship).
	auto thinks = [&](int i) {
		const int e = ships_[i].activity == Activity::Hot ? every : std::max(every, kWarmThinkEvery);
		return (int)((tick_ + i) % e) == 0;
	};
	lastScriptCost_ = 0;
	bool any = false;
	for (int i = 0; i < n; ++i)
		if (ships_[i].script >= 0 && !ships_[i].wrecked && thinks(i)) any = true;
	if (!any) return;

	// Snapshot of every ship, and what each side can see.
	std::vector<BodyState> center(n), origin(n);
	std::vector<char> alive(n);
	for (int i = 0; i < n; ++i) {
		alive[i] = !ships_[i].wrecked && !ships_[i].sys.destroyed;
		if (!ships_[i].wrecked) {
			center[i] = world_->centerState(ships_[i].body);
			origin[i] = world_->state(ships_[i].body);
		}
	}
	auto track = [&](int j, int from) {
		const HullDef& d = hulls_[ships_[j].hull];
		ScriptTrack t{};
		t.id = j;
		t.side = ships_[j].side;
		t.role = d.role.c_str();
		Vec3 p = center[j].globalPosition;
		b3Vec3 v = center[j].linearVelocity;
		if (ships_[j].side != ships_[from].side) {
			// Enemy: what the side's sensors last saw, dead-reckoned to now.
			const Track& k = knowledge(from)[j];
			double age = time() - k.seen;
			p = Vec3{k.pos.x + k.vel.x * age, k.pos.y + k.vel.y * age, k.pos.z + k.vel.z * age};
			v = k.vel;
			t.age = (float)age;
			t.fresh = k.fresh;
			t.bands = k.bands;
			t.error = k.error;
		}
		t.pos[0] = p.x;
		t.pos[1] = p.y;
		t.pos[2] = p.z;
		t.vel[0] = v.x;
		t.vel[1] = v.y;
		t.vel[2] = v.z;
		const Vec3& q = center[from].globalPosition;
		t.dist = std::sqrt((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) + (p.z - q.z) * (p.z - q.z));
		t.length = d.length;
		if (ships_[j].side != ships_[from].side && !knowledge(from)[j].classKnown) {  // heat, EM or grav only
			t.role = "unknown";
			t.length = 0;
		}
		t.health = ships_[j].side == ships_[from].side ? ships_[j].sys.structure / d.structureHP : -1.0f;
		return t;
	};

	// Derelicts are inert and plain to see (docs/wrecks.md): every script gets all of them.
	std::vector<int> derelicts;
	for (int j = 0; j < n; ++j)
		if (ships_[j].derelict) derelicts.push_back(j);
	std::vector<ScriptTrack> tracks, friends, wrecks;
	for (int i = 0; i < n; ++i) {
		Ship& s = ships_[i];
		if (s.script < 0 || !alive[i] || !thinks(i)) continue;
		const HullDef& def = hulls_[s.hull];
		tracks.clear();
		friends.clear();
		for (int j = 0; j < n; ++j) {
			if (j == i || !alive[j]) continue;
			if (ships_[j].side == s.side) friends.push_back(track(j, i));
			else if (j < (int)knowledge(i).size() && knowledge(i)[j].known) tracks.push_back(track(j, i));
		}
		wrecks.clear();
		for (int j : derelicts) {
			const BodyState c = world_->centerState(ships_[j].body);
			const HullDef& d = hulls_[ships_[j].hull];
			ScriptTrack t{};
			t.id = j;
			t.side = ships_[j].side;
			t.role = d.role.c_str();
			t.pos[0] = c.globalPosition.x;
			t.pos[1] = c.globalPosition.y;
			t.pos[2] = c.globalPosition.z;
			t.vel[0] = c.linearVelocity.x;
			t.vel[1] = c.linearVelocity.y;
			t.vel[2] = c.linearVelocity.z;
			const Vec3& q = center[i].globalPosition;
			const Vec3& p = c.globalPosition;
			t.dist = std::sqrt((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) + (p.z - q.z) * (p.z - q.z));
			t.length = d.length;
			t.health = std::max(0.0f, ships_[j].sys.structure / d.structureHP);
			t.crew = ships_[j].crew;
			wrecks.push_back(t);
		}
		ScriptSelf me{};
		me.id = i;
		me.side = s.side;
		me.role = def.role.c_str();
		me.name = def.name.c_str();
		me.pos[0] = center[i].globalPosition.x;
		me.pos[1] = center[i].globalPosition.y;
		me.pos[2] = center[i].globalPosition.z;
		me.vel[0] = center[i].linearVelocity.x;
		me.vel[1] = center[i].linearVelocity.y;
		me.vel[2] = center[i].linearVelocity.z;
		b3Vec3 f = b3RotateVector(origin[i].rotation, b3Vec3{0, 0, 1});
		me.fwd[0] = f.x;
		me.fwd[1] = f.y;
		me.fwd[2] = f.z;
		me.structure = s.sys.structure;
		me.structureMax = def.structureHP;
		me.health = s.sys.structure / def.structureHP;
		me.accel = s.sys.thrust / def.mass;
		me.accelMax = def.accel;
		me.g = shipG(i);
		me.gTolerance = def.gTolerance;
		me.gLimit = s.gLimit;
		me.turnShare = def.torque > 0 ? s.sys.torque / def.torque : 0;
		me.sensorRange = s.sys.sensorRange;
		float gunRange = 0;
		for (const ModuleDef& m : def.modules)
			if (m.type == ModuleType::Gun) gunRange = std::max(gunRange, m.range);
		me.gunRange = gunRange;
		me.fightRange = def.fightRange;
		me.cruiseSpeed = def.cruiseSpeed;
		me.length = def.length;
		me.guns = s.sys.gunsReady;
		me.hasOrder = s.playerOrder;
		me.fireAtWill = s.fireAtWill;
		me.cold = s.sys.cold;
		me.emcon = s.emcon;
		me.jamming = shipJamming(i);
		me.radarRange = s.sys.radarRange;
		me.lidarRange = s.sys.lidarRange;
		me.gravRange = s.sys.gravRange;
		me.jamRange = s.sys.jamRange;
		me.ram = s.ramTarget;
		me.linked = shipLinked(i);
		me.cruise = (int)s.cruise;
		me.cargoGas = (double)s.cargo[kGas];
		me.cargoMetal = (double)s.cargo[kMetal];
		me.holdCapacity = s.sys.holdCapacity;
		me.poolGas = (double)s.pool[kGas];
		me.poolMetal = (double)s.pool[kMetal];
		me.depotCapacity = s.sys.depotCapacity;
		static const char* kTaskNames[] = {"none", "harvest", "ferry", "unload"};
		me.task = kTaskNames[(int)s.task];
		static const char* kJobNames[] = {"none", "repair", "recrew", "rescue", "tow", "refurbish", "recycle"};
		me.job = kJobNames[(int)s.job];
		me.crew = s.crew;
		me.crewMax = def.crew;
		me.reserve = s.reserve;
		me.berths = def.berths;
		me.repairRate = s.sys.repairRate;
		me.time = time();
		me.tick = tick_;
		me.shield = s.sys.shield;
		me.shieldMax = s.sys.shieldMax;
		me.ammoEnergy = s.sys.ammo[kEnergy];
		me.ammoKinetic = s.sys.ammo[kKinetic];
		me.ammoMissile = s.sys.ammo[kMissile];
		me.lifeSupport = s.sys.lifeSupport;
		me.evade = s.evade;
		me.evading = s.evading;
		me.inCombat = shipInCombat(i);
		me.nukes = s.nukes;
		std::vector<Threat> seen;
		threats(i, seen);
		std::vector<ScriptThreat> st;
		for (const Threat& t : seen)
			st.push_back(ScriptThreat{t.kind == 0 ? "missile" : t.kind == 1 ? "slug" : "laser", t.nuclear, {t.pos.x, t.pos.y, t.pos.z}, {t.vel.x, t.vel.y, t.vel.z}, t.dist,
									  t.eta, t.miss});
		me.threats = &st;

		ScriptOrders o;
		std::string error;
		bool ok = scripts_->think(s.script, i, me, tracks, friends, o, error, &wrecks);
		lastScriptCost_ = std::max(lastScriptCost_, scripts_->lastCost());
		for (std::string& line : o.logs) scriptMessages_.push_back(ScriptMessage{i, false, std::move(line)});
		if (!ok) {
			scriptMessages_.push_back(ScriptMessage{i, true, error});
			continue;
		}
		if (!s.playerOrder) {  // the player's move order outranks the script's
			if (o.move || o.stop) clearCourseOrders(s);
			if (o.approach >= 0) scriptApproach(i, o.approach);
			if (o.orbit >= 0) scriptOrbit(i, o.orbit, o.orbitRadius);
			if (o.hide) orderHide(i, false);
			if (o.move) {
				s.ramTarget = -1;  // last order wins
				setCourse(i, Vec3{o.target[0], o.target[1], o.target[2]}, o.speed);
			} else if (o.stop) {
				s.ramTarget = -1;
				s.hasTarget = false;
			}
		}
		if (o.attack >= 0) s.scriptAim = o.attack;
		if (o.ram >= 0 && !s.playerOrder) orderRam(i, o.ram, false);
		if (o.fire >= 0) s.fireAtWill = o.fire == 1;
		if (o.cold >= 0) setRunCold(i, o.cold == 1);
		if (o.evade >= 0) s.evade = o.evade == 1;
		if (o.targetModule >= -1) s.targetModule = o.targetModule < 0 ? ModuleType::Count : (ModuleType)o.targetModule;
		if (o.loadNuke) loadNuke(i);
		if (o.launchNuke >= 0) launchNuke(i, o.launchNuke);
		if (o.emcon >= 0) setEmcon(i, o.emcon);
		if (o.jam >= 0) setJamming(i, o.jam == 1);
		if (o.gLimit > 0) setGLimit(i, o.gLimit);
		// Economy orders: like a move, they wait while the player (or a running task) has the ship.
		if (!s.playerOrder) {
			if (o.ferryFrom >= 0) orderFerry(i, o.ferryFrom, o.ferryTo);
			else if (o.harvest >= -1) orderHarvest(i, o.harvest);
			else if (o.unload) orderUnload(i);
			switch (o.wreckJob) {  // wreck jobs (docs/wrecks.md), also waiting on the player
				case 1: orderRepair(i, o.wreckTarget); break;
				case 2: orderRecrew(i, o.wreckTarget); break;
				case 3: orderRescue(i, o.wreckTarget); break;
				case 4: orderTow(i, o.wreckTarget, Vec3{o.towTo[0], o.towTo[1], o.towTo[2]}); break;
				case 5: orderRefurbish(i, o.wreckTarget, o.wreckYard); break;
				case 6: orderRecycle(i, o.wreckTarget, o.wreckYard); break;
				default: break;
			}
		}
	}
}

}  // namespace usg
