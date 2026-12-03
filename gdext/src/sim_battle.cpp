#include "sim_battle.h"

#include <cinttypes>
#include <cstdio>
#include <algorithm>

#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

using namespace godot;

SimBattle::SimBattle() = default;
SimBattle::~SimBattle() = default;

String SimBattle::start(const Dictionary& s, const Dictionary& designs) {
	usg::Battle::Settings settings;
	settings.workers = (int)s.get("workers", settings.workers);
	settings.seed = (uint64_t)(int64_t)s.get("seed", (int64_t)settings.seed);
	settings.shipsPerSide = (int)s.get("ships_per_side", settings.shipsPerSide);
	settings.debrisPieces = (int)s.get("debris_pieces", settings.debrisPieces);
	settings.autoFire = (bool)s.get("auto_fire", settings.autoFire);
	settings.fleetGap = (double)s.get("fleet_gap", settings.fleetGap);
	settings.cruiseDrive = (bool)s.get("cruise_drive", settings.cruiseDrive);
	settings.uplink = (bool)s.get("uplink", settings.uplink);
	settings.harvesters = (int)s.get("harvesters", settings.harvesters);
	settings.transports = (int)s.get("transports", settings.transports);
	settings.drones = (int)s.get("drones", settings.drones);
	settings.tenders = (int)s.get("tenders", settings.tenders);
	settings.startGas = (int64_t)s.get("start_gas", (int64_t)settings.startGas);
	settings.startMetal = (int64_t)s.get("start_metal", (int64_t)settings.startMetal);
	std::vector<usg::HullDef> hulls;
	Array keys = designs.keys();
	keys.sort();  // stable order regardless of how the caller filled the dictionary
	for (int i = 0; i < keys.size(); ++i) {
		String id = keys[i];
		String text = designs[id];
		usg::HullDef d;
		std::string err;
		if (!usg::ParseHullDef(text.utf8().get_data(), id.utf8().get_data(), d, err)) return String(err.c_str());
		hulls.push_back(std::move(d));
	}
	if (hulls.empty()) return "no ship designs given";
	// Combat hulls smallest first, then support hulls (economy) smallest first.
	std::stable_sort(hulls.begin(), hulls.end(), [](const usg::HullDef& a, const usg::HullDef& b) {
		return a.support() != b.support() ? b.support() : a.length < b.length;
	});
	// Optional map: its JSON text under "map".
	usg::MapDef map;
	bool hasMap = false;
	if (s.has("map")) {
		String text = s["map"];
		std::string err;
		if (!usg::ParseMapDef(text.utf8().get_data(), map, err)) return String(("map: " + err).c_str());
		hasMap = true;
	}
	battle_ = std::make_unique<usg::Battle>(settings, std::move(hulls), hasMap ? &map : nullptr);
	return String();
}

void SimBattle::step() {
	ERR_FAIL_COND_MSG(!battle_, "SimBattle.start() has not been called");
	battle_->step();
}

int64_t SimBattle::get_tick() const { return battle_ ? (int64_t)battle_->tick() : 0; }
double SimBattle::get_time() const { return battle_ ? battle_->time() : 0.0; }
double SimBattle::get_tick_seconds() const { return usg::Battle::kDt; }
double SimBattle::get_last_step_ms() const { return battle_ ? battle_->lastStepMs() : 0.0; }

String SimBattle::get_state_hash() const {
	if (!battle_) return String();
	char buf[17];
	std::snprintf(buf, sizeof buf, "%016" PRIx64, battle_->stateHash());
	return String(buf);
}

static Vector3 V(b3Vec3 v) { return Vector3(v.x, v.y, v.z); }

Array SimBattle::get_classes() const {
	Array out;
	if (!battle_) return out;
	static const char* faces[] = {"bow", "stern", "dorsal", "ventral", "port", "starboard"};
	for (const usg::HullDef& h : battle_->hulls()) {
		Dictionary d;
		d["id"] = String(h.id.c_str());
		d["name"] = String(h.name.c_str());
		d["role"] = String(h.role.c_str());
		d["length"] = h.length;
		d["max_speed"] = h.cruiseSpeed;
		d["mass"] = h.mass;
		d["accel"] = h.accel;
		d["turn_accel"] = h.turnAccel;
		d["power_output"] = h.powerOutput;
		d["power_draw"] = h.powerDraw;
		d["structure"] = h.structureHP;
		d["centre_of_mass"] = V(h.centerOfMass);
		Dictionary armour;
		for (int f = 0; f < usg::kFaceCount; ++f) armour[faces[f]] = h.armour[f];
		d["armour"] = armour;
		PackedFloat32Array boxes;
		for (const usg::HullBox& b : h.boxes)
			for (float f : {b.half.x, b.half.y, b.half.z, b.center.x, b.center.y, b.center.z}) boxes.push_back(f);
		d["hull_boxes"] = boxes;
		Array mods;
		for (const usg::ModuleDef& m : h.modules) {
			Dictionary md;
			md["type"] = String(usg::ModuleTypeName(m.type));
			md["name"] = String(m.name.c_str());
			md["half"] = V(m.half);
			md["at"] = V(m.center);
			md["hp"] = m.hp;
			md["armour"] = m.armour;
			md["power"] = m.power;
			if (m.type == usg::ModuleType::Gun) {
				md["kind"] = String(usg::WeaponKindName(m.kind));
				md["facing"] = V(m.facing);
				md["arc"] = m.arc;
				md["range"] = m.range;
			}
			mods.push_back(md);
		}
		d["modules"] = mods;
		out.push_back(d);
	}
	return out;
}

Dictionary SimBattle::get_ship_status(int ship) const {
	Dictionary d;
	ERR_FAIL_COND_V(!battle_ || ship < 0 || ship >= battle_->shipCount(), d);
	const usg::HullDef& h = battle_->hulls()[battle_->shipHull(ship)];
	const usg::ShipSystems& s = battle_->shipSystems(ship);
	d["destroyed"] = s.destroyed;
	d["emcon"] = battle_->shipEmcon(ship);
	d["jamming"] = battle_->shipJamming(ship);
	d["radar_range"] = s.radarRange;
	d["lidar_range"] = s.lidarRange;
	d["grav_range"] = s.gravRange;
	d["jam_range"] = s.jamRange;
	d["emission"] = battle_->shipEmission(ship);  // m: how far a frigate's passive sensor hears it
	// Own signature (docs/sensors.md): how far reference enemy sensors pick this ship up now.
	usg::Battle::Signature sig = battle_->signature(ship);
	d["sig_visual"] = sig.visual;
	d["sig_thermal"] = sig.thermal;
	d["sig_radar"] = sig.radar;
	d["sig_em"] = sig.em;
	d["sig_grav"] = sig.grav;
	d["spotted"] = (int)battle_->spottedBy(ship);
	d["activity"] = (int)battle_->shipActivity(ship);  // 0 hot, 1 warm, 2 cold (docs/scale.md)  // bands the enemy picture has it in now, 0 none
	d["derelict"] = battle_->shipDerelict(ship);
	d["broken"] = battle_->shipBroken(ship);
	d["crew"] = battle_->shipCrew(ship);
	d["crew_max"] = battle_->shipCrewMax(ship);
	d["salvage"] = battle_->shipSalvage(ship);  // salvage entry of a derelict, -1 none
	d["reserve"] = battle_->shipReserve(ship);  // spare crew
	d["berths"] = battle_->shipBerths(ship);
	d["repair_rate"] = s.repairRate;
	d["job"] = (int)battle_->shipJob(ship);  // 0 none, 1 repair, 2 recrew, 3 rescue, 4 tow, 5 refurbish, 6 recycle
	d["job_target"] = battle_->shipJobTarget(ship);
	d["towing"] = battle_->shipTowing(ship);
	d["towed_by"] = battle_->shipTowedBy(ship);
	d["yard_work"] = (int)battle_->shipYardWork(ship);  // 0 none, 1 refit, 2 recycle
	d["yard"] = battle_->shipYard(ship);
	d["is_yard"] = battle_->isYard(ship);
	d["build_waiting"] = battle_->buildWaiting(ship);  // the head job waits for resources or crew
	Array bq;
	for (const usg::Battle::BuildJob& j : battle_->buildQueue(ship)) {
		Dictionary jd;
		jd["hull"] = j.hull;
		jd["left"] = j.left;
		jd["total"] = battle_->buildCost(j.hull).seconds;
		jd["paid"] = j.paid;
		bq.push_back(jd);
	}
	d["build_queue"] = bq;
	d["structure"] = s.structure;
	d["structure_max"] = h.structureHP;
	d["power_output"] = s.powerOutput;
	d["power_draw"] = s.powerDraw;
	d["accel"] = s.thrust / battle_->shipMass(ship);  // with cargo
	d["mass_now"] = battle_->shipMass(ship);
	d["cargo_gas"] = (int64_t)battle_->shipCargo(ship, usg::kGas);
	d["cargo_metal"] = (int64_t)battle_->shipCargo(ship, usg::kMetal);
	d["hold_capacity"] = s.holdCapacity;
	d["pool_gas"] = (int64_t)battle_->shipPool(ship, usg::kGas);
	d["pool_metal"] = (int64_t)battle_->shipPool(ship, usg::kMetal);
	d["depot_capacity"] = s.depotCapacity;
	d["task"] = (int)battle_->shipTask(ship);  // 0 none, 1 harvest, 2 ferry, 3 unload
	d["task_returning"] = battle_->shipReturning(ship);
	d["task_dock"] = battle_->shipDock(ship);
	d["task_source"] = (int)battle_->shipSource(ship).kind;  // -1 none, 0 nebula, 1 asteroid, 2 wreck
	d["turn_share"] = h.torque > 0 ? s.torque / h.torque : 0.0f;
	d["sensor_range"] = s.sensorRange;
	d["guns_ready"] = s.gunsReady;
	// Weapons and defences (docs/weapons.md). Ammo values are -1 for unlimited.
	d["shield"] = s.shield;
	d["shield_max"] = s.shieldMax;
	d["life_support"] = s.lifeSupport;
	d["in_combat"] = battle_->shipInCombat(ship);
	d["ammo_energy"] = s.ammo[usg::kEnergy];
	d["ammo_kinetic"] = s.ammo[usg::kKinetic];
	d["ammo_missile"] = s.ammo[usg::kMissile];
	d["arsenal_energy"] = h.arsenal[usg::kEnergy];
	d["arsenal_kinetic"] = h.arsenal[usg::kKinetic];
	d["arsenal_missile"] = h.arsenal[usg::kMissile];
	d["nukes"] = battle_->shipNukes(ship);
	d["evade"] = battle_->shipEvade(ship);
	d["evading"] = battle_->shipEvading(ship);
	d["target_module"] = String(battle_->shipTargetModule(ship) == usg::ModuleType::Count ? "" : usg::ModuleTypeName(battle_->shipTargetModule(ship)));
	d["player_order"] = battle_->shipHasPlayerOrder(ship);
	d["cold"] = s.cold;
	d["heat"] = battle_->shipHeat(ship);
	d["script"] = String(battle_->shipScript(ship).c_str());
	d["linked"] = battle_->shipLinked(ship);
	d["uplink_range"] = s.uplinkRange;
	d["mothership"] = battle_->mothership(battle_->shipSide(ship)) == ship;
	d["fire_at_will"] = battle_->shipFireAtWill(ship);
	d["hold_fire"] = battle_->shipHoldFire(ship);
	d["attack_target"] = battle_->shipAttackTarget(ship);
	d["cruise"] = (int)battle_->shipCruise(ship);  // 0 off, 1 spooling, 2 cruising
	d["cruise_speed_now"] = battle_->shipCruiseSpeed(ship);
	d["g"] = battle_->shipG(ship);                      // acceleration from its own burns, in g
	d["g_tolerance"] = battle_->shipGTolerance(ship);  // crew tolerance in g, 0 unmanned
	d["g_limit"] = battle_->shipGLimit(ship);
	d["hiding"] = battle_->shipHiding(ship);            // on a hide order
	d["fly_past"] = battle_->shipFlyPast(ship);        // this attack run flies past the target
	PackedFloat32Array hp, power;
	PackedInt32Array state;
	for (size_t i = 0; i < h.modules.size(); ++i) {
		hp.push_back(std::max(0.0f, s.hp[i]) / h.modules[i].hp);
		power.push_back(s.powerFraction[i]);
		state.push_back((int)s.state[i]);
	}
	d["module_hp"] = hp;
	d["module_state"] = state;
	d["module_power"] = power;
	return d;
}

PackedInt32Array SimBattle::get_ship_flags() const {
	PackedInt32Array a;
	if (!battle_) return a;
	for (int i = 0; i < battle_->shipCount(); ++i) {
		const usg::ShipSystems& s = battle_->shipSystems(i);
		int f = 0;
		if (battle_->shipBroken(i)) {
			f = 4;
		} else if (s.destroyed) {
			f = 3;
		} else if (s.thrust <= 0 || s.powerOutput <= 0) {
			f = 2;
		} else {
			for (usg::ModuleState st : s.state)
				if (st != usg::ModuleState::Ok) f = 1;
		}
		a.push_back(f);
	}
	return a;
}

Dictionary SimBattle::fire(const Vector3& from, const Vector3& dir, double damage, double penetration, const Vector3& origin) {
	Dictionary d;
	ERR_FAIL_COND_V(!battle_, d);
	Vector3 n = dir.normalized();
	usg::FireResult r = battle_->fire(usg::Vec3{(double)from.x + origin.x, (double)from.y + origin.y, (double)from.z + origin.z},
									  b3Vec3{(float)n.x, (float)n.y, (float)n.z}, usg::Shot{(float)damage, (float)penetration});
	d["ship"] = r.ship;
	if (r.ship < 0) return d;
	const usg::HullDef& h = battle_->hulls()[battle_->shipHull(r.ship)];
	const usg::ShipSystems& s = battle_->shipSystems(r.ship);
	d["penetrated"] = r.hit.penetrated;
	d["face"] = String(usg::FaceName(r.hit.face));
	d["structure_damage"] = r.hit.structureDamage;
	d["destroyed"] = r.hit.shipDestroyed;
	d["distance"] = r.hit.t;
	Array mods;
	for (size_t k = 0; k < r.hit.modules.size(); ++k) {
		int m = r.hit.modules[k];
		Dictionary md;
		md["name"] = String(h.modules[m].name.c_str());
		md["damage"] = r.hit.moduleDamage[k];
		md["state"] = (int)s.state[m];
		mods.push_back(md);
	}
	d["modules"] = mods;
	return d;
}

int SimBattle::get_ship_count() const { return battle_ ? battle_->shipCount() : 0; }

PackedInt32Array SimBattle::get_ship_classes() const {
	PackedInt32Array a;
	if (!battle_) return a;
	a.resize(battle_->shipCount());
	for (int i = 0; i < battle_->shipCount(); ++i) a.set(i, battle_->shipHull(i));
	return a;
}

PackedInt32Array SimBattle::get_ship_sides() const {
	PackedInt32Array a;
	if (!battle_) return a;
	a.resize(battle_->shipCount());
	for (int i = 0; i < battle_->shipCount(); ++i) a.set(i, battle_->shipSide(i));
	return a;
}

PackedFloat32Array SimBattle::get_ship_transforms(const Vector3& origin) const {
	PackedFloat32Array a;
	if (!battle_) return a;
	int n = battle_->shipCount();
	a.resize(n * 7);
	float* w = a.ptrw();
	for (int i = 0; i < n; ++i) {
		usg::ShipView v = battle_->shipView(i);
		w[i * 7 + 0] = (float)(v.position.x - origin.x);
		w[i * 7 + 1] = (float)(v.position.y - origin.y);
		w[i * 7 + 2] = (float)(v.position.z - origin.z);
		w[i * 7 + 3] = v.rotation.v.x;
		w[i * 7 + 4] = v.rotation.v.y;
		w[i * 7 + 5] = v.rotation.v.z;
		w[i * 7 + 6] = v.rotation.s;
	}
	return a;
}

PackedFloat32Array SimBattle::get_ship_velocities() const {
	PackedFloat32Array a;
	if (!battle_) return a;
	int n = battle_->shipCount();
	a.resize(n * 3);
	float* w = a.ptrw();
	for (int i = 0; i < n; ++i) {
		usg::ShipView v = battle_->shipView(i);
		w[i * 3 + 0] = v.velocity.x;
		w[i * 3 + 1] = v.velocity.y;
		w[i * 3 + 2] = v.velocity.z;
	}
	return a;
}

void SimBattle::order_move(int ship, const Vector3& target, const Vector3& origin, double speed) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Vec3 p{(double)target.x + origin.x, (double)target.y + origin.y, (double)target.z + origin.z};
	usg::Battle* b = battle_.get();
	float cap = (float)speed;
	b->command(ship, [b, ship, p, cap] { b->orderMove(ship, p, cap); });  // travels the uplink; lost if cut off
}

PackedFloat32Array SimBattle::get_tracks(int side, const Vector3& origin) const {
	PackedFloat32Array a;
	ERR_FAIL_COND_V(!battle_ || side < 0 || side > 1, a);
	const auto& tr = battle_->tracks(side);
	double now = battle_->time();
	for (size_t j = 0; j < tr.size(); ++j) {
		const usg::Track& t = tr[j];
		if (!t.known) continue;
		double age = now - t.seen;
		for (float f : {(float)j, (float)(t.pos.x + t.vel.x * age - origin.x), (float)(t.pos.y + t.vel.y * age - origin.y),
						(float)(t.pos.z + t.vel.z * age - origin.z), (float)age, t.fresh ? 1.0f : 0.0f, (float)(t.bands | (t.classKnown ? 64 : 0)), t.error})
			a.push_back(f);
	}
	return a;
}

void SimBattle::set_emcon(int ship, int level) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, level] { b->setEmcon(ship, level); });
}

void SimBattle::set_jamming(int ship, bool on) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, on] { b->setJamming(ship, on); });
}

void SimBattle::set_g_limit(int ship, double limit) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	float k = (float)limit;
	b->command(ship, [b, ship, k] { b->setGLimit(ship, k); });  // an order: travels the uplink
}

void SimBattle::set_run_cold(int ship, bool cold) {
	ERR_FAIL_COND(!battle_);
	battle_->setRunCold(ship, cold);
}

String SimBattle::load_script(const String& name, const String& source) {
	ERR_FAIL_COND_V(!battle_, "SimBattle.start() has not been called");
	std::string err;
	if (!battle_->loadScript(name.utf8().get_data(), source.utf8().get_data(), err)) return String::utf8(err.c_str());
	return String();
}

bool SimBattle::set_ship_script(int ship, const String& name) {
	ERR_FAIL_COND_V(!battle_, false);
	return battle_->setShipScript(ship, name.utf8().get_data());
}

String SimBattle::get_ship_script(int ship) const {
	ERR_FAIL_COND_V(!battle_ || ship < 0 || ship >= battle_->shipCount(), String());
	return String(battle_->shipScript(ship).c_str());
}

Array SimBattle::get_script_messages() const {
	Array out;
	if (!battle_) return out;
	for (const usg::ScriptMessage& m : battle_->scriptMessages()) {
		Dictionary d;
		d["ship"] = m.ship;
		d["error"] = m.error;
		d["text"] = String::utf8(m.text.c_str());
		out.push_back(d);
	}
	return out;
}

void SimBattle::order_stop(int ship) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship] { b->orderStop(ship); });
}

void SimBattle::order_ram(int ship, int target) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, target] { b->orderRam(ship, target); });
}

void SimBattle::order_attack(int ship, int target) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, target] { b->orderAttack(ship, target); });
}

// Hide behind the nearest rock from the nearest known enemy (travels the uplink like any order).
void SimBattle::order_hide(int ship) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship] { b->orderHide(ship); });
}

void SimBattle::order_harvest(int ship, int want) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, want] { b->orderHarvest(ship, want); });  // travels the uplink like any order
}

void SimBattle::order_ferry(int ship, int from, int to) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, from, to] { b->orderFerry(ship, from, to); });  // travels the uplink like any order
}

void SimBattle::order_unload(int ship, int depot) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, depot] { b->orderUnload(ship, depot); });  // travels the uplink like any order
}

void SimBattle::set_cargo(int ship, int64_t gas, int64_t metal) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	battle_->setCargo(ship, gas, metal);
}

void SimBattle::order_repair(int ship, int target) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, target] { b->orderRepair(ship, target); });
}

void SimBattle::order_recrew(int ship, int target) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, target] { b->orderRecrew(ship, target); });
}

void SimBattle::order_rescue(int ship, int target) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, target] { b->orderRescue(ship, target); });
}

void SimBattle::order_tow(int ship, int target, const Vector3& to, const Vector3& origin) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Vec3 p{(double)to.x + origin.x, (double)to.y + origin.y, (double)to.z + origin.z};
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, target, p] { b->orderTow(ship, target, p); });
}

void SimBattle::order_refurbish(int ship, int target, int yard) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, target, yard] { b->orderRefurbish(ship, target, yard); });
}

void SimBattle::order_recycle(int ship, int target, int yard) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, target, yard] { b->orderRecycle(ship, target, yard); });
}

void SimBattle::order_build(int yard, int hull) {
	ERR_FAIL_COND(!battle_ || yard < 0 || yard >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(yard, [b, yard, hull] { b->orderBuild(yard, hull); });
}

void SimBattle::cancel_build(int yard, int index) {
	ERR_FAIL_COND(!battle_ || yard < 0 || yard >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(yard, [b, yard, index] { b->cancelBuild(yard, index); });
}

Dictionary SimBattle::get_build_cost(int hull) const {
	Dictionary d;
	ERR_FAIL_COND_V(!battle_, d);
	usg::Battle::BuildCost c = battle_->buildCost(hull);
	d["gas"] = (int64_t)c.gas;
	d["metal"] = (int64_t)c.metal;
	d["crew"] = c.crew;
	d["seconds"] = c.seconds;
	return d;
}

bool SimBattle::can_build(int yard, int hull) const {
	return battle_ && battle_->canBuild(yard, hull);
}

int SimBattle::get_ship_attack(int ship) const {
	ERR_FAIL_COND_V(!battle_ || ship < 0 || ship >= battle_->shipCount(), -1);
	return battle_->shipAttackTarget(ship);
}

void SimBattle::set_hold_fire(int ship, bool on) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, on] { b->setHoldFire(ship, on); });
}

void SimBattle::set_evade(int ship, bool on) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, on] { b->setEvade(ship, on); });
}

void SimBattle::set_target_module(int ship, const String& type) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::ModuleType t = usg::ModuleType::Count;
	std::string name = type.utf8().get_data();
	for (int k = 0; k < (int)usg::ModuleType::Count; ++k)
		if (name == usg::ModuleTypeName((usg::ModuleType)k)) t = (usg::ModuleType)k;
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, t] { b->setTargetModule(ship, t); });
}

void SimBattle::load_nuke(int ship) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship] { b->loadNuke(ship); });
}

void SimBattle::launch_nuke(int ship, int target) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Battle* b = battle_.get();
	b->command(ship, [b, ship, target] { b->launchNuke(ship, target); });
}

PackedFloat32Array SimBattle::get_missiles(const Vector3& origin) const {
	PackedFloat32Array a;
	if (!battle_) return a;
	for (const usg::Missile& m : battle_->missiles())
		for (float f : {(float)(m.pos.x - origin.x), (float)(m.pos.y - origin.y), (float)(m.pos.z - origin.z), m.vel.x, m.vel.y, m.vel.z,
						(float)m.side, m.nuclear ? 1.0f : 0.0f, (float)m.target})
			a.push_back(f);
	return a;
}

PackedFloat32Array SimBattle::get_beams(const Vector3& origin) const {
	PackedFloat32Array a;
	if (!battle_) return a;
	for (const usg::BattleEvent& e : battle_->events())
		if (e.type == usg::BattleEvent::Beam)
			for (float f : {(float)(e.from.x - origin.x), (float)(e.from.y - origin.y), (float)(e.from.z - origin.z), (float)(e.pos.x - origin.x),
							(float)(e.pos.y - origin.y), (float)(e.pos.z - origin.z), e.ship >= 0 ? 1.0f : 0.0f})
				a.push_back(f);
	return a;
}

PackedInt32Array SimBattle::get_ship_detections(int ship) const {
	PackedInt32Array a;
	ERR_FAIL_COND_V(!battle_ || ship < 0 || ship >= battle_->shipCount(), a);
	for (int j = 0; j < battle_->shipCount(); ++j) {
		uint8_t bands = battle_->shipDetects(ship, j);
		if (!bands) continue;
		a.push_back(j);
		a.push_back(bands);
	}
	return a;
}

Dictionary SimBattle::get_sensor_reach(int ship) const {
	Dictionary d;
	ERR_FAIL_COND_V(!battle_ || ship < 0 || ship >= battle_->shipCount(), d);
	PackedFloat32Array vis;
	for (int h = 0; h < (int)battle_->hulls().size(); ++h) vis.push_back((float)battle_->visualReach(ship, h));
	d["visual"] = vis;
	// Reference heats for a frigate: full burn, running cold, on the cruise drive (see docs/sensors.md).
	d["thermal_burn"] = battle_->thermalReach(ship, 2.2e10);
	d["thermal_cold"] = battle_->thermalReach(ship, 4.4e8);
	d["thermal_cruise"] = battle_->thermalReach(ship, 2.2e10 * usg::Battle::kCruiseHeat);
	d["uplink"] = battle_->shipSystems(ship).uplinkRange;
	d["radar"] = battle_->shipSystems(ship).radarRange;  // on a frigate-sized hull
	d["lidar"] = battle_->shipSystems(ship).lidarRange;
	d["grav"] = battle_->shipSystems(ship).gravRange;    // on a frigate at full burn
	d["jam"] = battle_->shipSystems(ship).jamRange;
	return d;
}

Array SimBattle::get_relays(const Vector3& origin) const {
	Array out;
	if (!battle_) return out;
	for (int r = 0; r < (int)battle_->relays().size(); ++r) {
		const usg::RelayDef& rl = battle_->relays()[r];
		Dictionary d;
		d["position"] = Vector3((float)(rl.center.x - origin.x), (float)(rl.center.y - origin.y), (float)(rl.center.z - origin.z));
		d["range"] = rl.range;
		d["radius"] = rl.radius;
		d["holder"] = battle_->relayHolder(r);
		d["side"] = battle_->relaySide(r);
		out.push_back(d);
	}
	return out;
}

PackedInt32Array SimBattle::get_ship_groups() const {
	PackedInt32Array a;
	if (!battle_) return a;
	for (int i = 0; i < battle_->shipCount(); ++i) a.push_back(battle_->shipGroup(i));
	return a;
}

float SimBattle::get_order_delay(int ship) const {
	ERR_FAIL_COND_V(!battle_ || ship < 0 || ship >= battle_->shipCount(), 0.0f);
	return (float)battle_->orderDelay(ship);
}

int SimBattle::get_orders_in_flight(int ship) const {
	ERR_FAIL_COND_V(!battle_ || ship < 0 || ship >= battle_->shipCount(), 0);
	return battle_->ordersInFlight(ship);
}

bool SimBattle::can_link_at(int ship, const Vector3& position, const Vector3& origin) const {
	ERR_FAIL_COND_V(!battle_ || ship < 0 || ship >= battle_->shipCount(), false);
	return battle_->linkableAt(ship, usg::Vec3{(double)position.x + origin.x, (double)position.y + origin.y, (double)position.z + origin.z});
}

void SimBattle::place_ship(int ship, const Vector3& position, const Quaternion& rotation, const Vector3& velocity, const Vector3& origin) {
	ERR_FAIL_COND(!battle_ || ship < 0 || ship >= battle_->shipCount());
	usg::Vec3 p{(double)position.x + origin.x, (double)position.y + origin.y, (double)position.z + origin.z};
	battle_->placeShip(ship, p, b3Quat{{(float)rotation.x, (float)rotation.y, (float)rotation.z}, (float)rotation.w},
					   b3Vec3{(float)velocity.x, (float)velocity.y, (float)velocity.z});
}

PackedInt32Array SimBattle::get_uplinks() const {
	PackedInt32Array a;
	if (!battle_) return a;
	for (int i = 0; i < battle_->shipCount(); ++i) a.push_back(battle_->shipLinked(i) ? battle_->uplinkParent(i) : -2);
	return a;
}

PackedFloat32Array SimBattle::get_asteroids(const Vector3& origin) const {
	PackedFloat32Array a;
	if (!battle_) return a;
	for (const usg::AsteroidDef& r : battle_->asteroids())
		for (float f : {(float)(r.center.x - origin.x), (float)(r.center.y - origin.y), (float)(r.center.z - origin.z), (float)r.radius})
			a.push_back(f);
	return a;
}

PackedFloat32Array SimBattle::get_nebulae(const Vector3& origin) const {
	PackedFloat32Array a;
	if (!battle_) return a;
	for (const usg::NebulaDef& n : battle_->nebulae())
		for (float f : {(float)(n.center.x - origin.x), (float)(n.center.y - origin.y), (float)(n.center.z - origin.z), (float)n.radius})
			a.push_back(f);
	return a;
}

PackedVector3Array SimBattle::get_ship_path(int ship, const Vector3& origin) const {
	PackedVector3Array a;
	ERR_FAIL_COND_V(!battle_ || ship < 0 || ship >= battle_->shipCount(), a);
	if (!battle_->shipHasTarget(ship)) return a;
	const auto& path = battle_->shipPath(ship);
	for (size_t k = battle_->shipLeg(ship); k < path.size(); ++k)
		a.push_back(Vector3((float)(path[k].x - origin.x), (float)(path[k].y - origin.y), (float)(path[k].z - origin.z)));
	return a;
}

Dictionary SimBattle::get_side_status(int side) const {
	Dictionary d;
	ERR_FAIL_COND_V(!battle_ || side < 0 || side > 1, d);
	d["mothership"] = battle_->mothership(side);
	d["takeover"] = battle_->takeoverPending(side);
	d["defeated"] = battle_->sideDefeated(side);
	// Economy: totals over the side's depots and holds.
	int64_t gas = 0, metal = 0, cargoGas = 0, cargoMetal = 0;
	double cap = 0;
	for (int i = 0; i < battle_->shipCount(); ++i) {
		if (battle_->shipSide(i) != side || battle_->shipWrecked(i)) continue;
		gas += battle_->shipPool(i, usg::kGas);
		metal += battle_->shipPool(i, usg::kMetal);
		cargoGas += battle_->shipCargo(i, usg::kGas);
		cargoMetal += battle_->shipCargo(i, usg::kMetal);
		cap += battle_->shipDepotCapacity(i);
	}
	d["gas"] = gas;
	d["metal"] = metal;
	d["depot_capacity"] = cap;
	d["cargo_gas"] = cargoGas;
	d["cargo_metal"] = cargoMetal;
	return d;
}

int SimBattle::get_ship_ram(int ship) const {
	ERR_FAIL_COND_V(!battle_ || ship < 0 || ship >= battle_->shipCount(), -1);
	return battle_->shipRamTarget(ship);
}

PackedFloat32Array SimBattle::get_debris_near(const Vector3& center, double half, int max_count, const Vector3& origin) {
	PackedFloat32Array a;
	if (!battle_) return a;
	usg::AABB box;
	const double c[3] = {(double)center.x + origin.x, (double)center.y + origin.y, (double)center.z + origin.z};
	for (int k = 0; k < 3; ++k) {
		box.lo[k] = c[k] - half;
		box.hi[k] = c[k] + half;
	}
	std::vector<usg::Battle::DebrisView> views;
	battle_->debrisNear(box, views);
	// Ship wreckage first, so it is never cut off by max_count behind the rock field.
	std::stable_sort(views.begin(), views.end(), [](const usg::Battle::DebrisView& x, const usg::Battle::DebrisView& y) { return x.kind > y.kind; });
	int n = std::min<int>((int)views.size(), max_count);
	a.resize(n * 11);
	float* w = a.ptrw();
	for (int i = 0; i < n; ++i) {
		const usg::Battle::DebrisView& v = views[i];
		float* o = w + i * 11;
		o[0] = (float)(v.pos.x - origin.x);
		o[1] = (float)(v.pos.y - origin.y);
		o[2] = (float)(v.pos.z - origin.z);
		o[3] = v.half.x;
		o[4] = v.half.y;
		o[5] = v.half.z;
		o[6] = v.rot.v.x;
		o[7] = v.rot.v.y;
		o[8] = v.rot.v.z;
		o[9] = v.rot.s;
		o[10] = (float)v.kind;
	}
	return a;
}

PackedFloat32Array SimBattle::get_projectiles(const Vector3& origin) const {
	PackedFloat32Array a;
	if (!battle_) return a;
	const auto& ps = battle_->projectiles();
	a.resize((int64_t)ps.size() * 7);
	float* w = a.ptrw();
	for (size_t i = 0; i < ps.size(); ++i) {
		float* o = w + i * 7;
		o[0] = (float)(ps[i].pos.x - origin.x);
		o[1] = (float)(ps[i].pos.y - origin.y);
		o[2] = (float)(ps[i].pos.z - origin.z);
		o[3] = ps[i].vel.x;
		o[4] = ps[i].vel.y;
		o[5] = ps[i].vel.z;
		o[6] = (float)ps[i].side;
	}
	return a;
}

PackedFloat32Array SimBattle::get_events(const Vector3& origin) const {
	PackedFloat32Array a;
	if (!battle_) return a;
	for (const usg::BattleEvent& e : battle_->events())
		for (float f : {(float)e.type, (float)(e.pos.x - origin.x), (float)(e.pos.y - origin.y), (float)(e.pos.z - origin.z), e.size, (float)e.ship})
			a.push_back(f);
	return a;
}

Dictionary SimBattle::get_totals() const {
	Dictionary d;
	if (!battle_) return d;
	int act[3] = {0, 0, 0};
	for (int i = 0; i < battle_->shipCount(); ++i)
		if (!battle_->shipWrecked(i)) ++act[(int)battle_->shipActivity(i)];
	d["hot"] = act[0];
	d["warm"] = act[1];
	d["cold"] = act[2];
	const usg::Battle::Totals& t = battle_->totals();
	d["rounds"] = (int64_t)t.roundsFired;
	d["hits"] = (int64_t)t.hits;
	d["penetrations"] = (int64_t)t.penetrations;
	d["destroyed"] = (int64_t)t.shipsDestroyed;
	d["derelicts"] = (int64_t)t.derelicts;
	d["broken_up"] = (int64_t)t.brokenUp;
	d["crew_lost"] = (int64_t)t.crewLost;
	d["revived"] = (int64_t)t.revived;
	d["captured"] = (int64_t)t.captured;
	d["recycled"] = (int64_t)t.recycled;
	d["rescued"] = (int64_t)t.rescued;
	d["prisoners"] = (int64_t)t.prisoners;
	d["wreck_pieces"] = (int64_t)t.wreckPieces;
	d["impacts"] = (int64_t)t.impacts;
	d["rams"] = (int64_t)t.rams;
	return d;
}

PackedFloat32Array SimBattle::get_gun_dirs() const {
	PackedFloat32Array a;
	if (!battle_) return a;
	for (int i = 0; i < battle_->shipCount(); ++i) {
		const usg::HullDef& h = battle_->hulls()[battle_->shipHull(i)];
		for (size_t m = 0; m < h.modules.size(); ++m) {
			if (h.modules[m].type != usg::ModuleType::Gun) continue;
			b3Vec3 d = battle_->gunDir(i, (int)m);
			for (float f : {d.x, d.y, d.z}) a.push_back(f);
		}
	}
	return a;
}

PackedInt32Array SimBattle::get_ship_orbits() const {
	PackedInt32Array a;
	if (!battle_) return a;
	for (int i = 0; i < battle_->shipCount(); ++i) a.push_back(battle_->shipOrbiting(i));
	return a;
}

PackedInt32Array SimBattle::get_ship_aims() const {
	PackedInt32Array a;
	if (!battle_) return a;
	for (int i = 0; i < battle_->shipCount(); ++i) a.push_back(battle_->shipAim(i));
	return a;
}

int SimBattle::get_debris_total() const { return battle_ ? (int)battle_->debris().size() : 0; }
int SimBattle::get_debris_awake() const { return battle_ ? (int)battle_->debris().awakeIds().size() : 0; }

void SimBattle::_bind_methods() {
	ClassDB::bind_method(D_METHOD("start", "settings", "designs"), &SimBattle::start);
	ClassDB::bind_method(D_METHOD("get_ship_status", "ship"), &SimBattle::get_ship_status);
	ClassDB::bind_method(D_METHOD("get_ship_flags"), &SimBattle::get_ship_flags);
	ClassDB::bind_method(D_METHOD("fire", "from", "dir", "damage", "penetration", "origin"), &SimBattle::fire);
	ClassDB::bind_method(D_METHOD("step"), &SimBattle::step);
	ClassDB::bind_method(D_METHOD("get_tick"), &SimBattle::get_tick);
	ClassDB::bind_method(D_METHOD("get_time"), &SimBattle::get_time);
	ClassDB::bind_method(D_METHOD("get_tick_seconds"), &SimBattle::get_tick_seconds);
	ClassDB::bind_method(D_METHOD("get_last_step_ms"), &SimBattle::get_last_step_ms);
	ClassDB::bind_method(D_METHOD("get_state_hash"), &SimBattle::get_state_hash);
	ClassDB::bind_method(D_METHOD("get_classes"), &SimBattle::get_classes);
	ClassDB::bind_method(D_METHOD("get_ship_count"), &SimBattle::get_ship_count);
	ClassDB::bind_method(D_METHOD("get_ship_classes"), &SimBattle::get_ship_classes);
	ClassDB::bind_method(D_METHOD("get_ship_sides"), &SimBattle::get_ship_sides);
	ClassDB::bind_method(D_METHOD("get_ship_transforms", "origin"), &SimBattle::get_ship_transforms);
	ClassDB::bind_method(D_METHOD("get_ship_velocities"), &SimBattle::get_ship_velocities);
	ClassDB::bind_method(D_METHOD("order_move", "ship", "target", "origin", "speed"), &SimBattle::order_move, DEFVAL(0.0));
	ClassDB::bind_method(D_METHOD("order_stop", "ship"), &SimBattle::order_stop);
	ClassDB::bind_method(D_METHOD("order_ram", "ship", "target"), &SimBattle::order_ram);
	ClassDB::bind_method(D_METHOD("get_ship_ram", "ship"), &SimBattle::get_ship_ram);
	ClassDB::bind_method(D_METHOD("order_attack", "ship", "target"), &SimBattle::order_attack);
	ClassDB::bind_method(D_METHOD("order_hide", "ship"), &SimBattle::order_hide);
	ClassDB::bind_method(D_METHOD("set_evade", "ship", "on"), &SimBattle::set_evade);
	ClassDB::bind_method(D_METHOD("set_target_module", "ship", "type"), &SimBattle::set_target_module);
	ClassDB::bind_method(D_METHOD("load_nuke", "ship"), &SimBattle::load_nuke);
	ClassDB::bind_method(D_METHOD("launch_nuke", "ship", "target"), &SimBattle::launch_nuke);
	ClassDB::bind_method(D_METHOD("get_missiles", "origin"), &SimBattle::get_missiles);
	ClassDB::bind_method(D_METHOD("get_beams", "origin"), &SimBattle::get_beams);
	ClassDB::bind_method(D_METHOD("get_ship_attack", "ship"), &SimBattle::get_ship_attack);
	ClassDB::bind_method(D_METHOD("order_harvest", "ship", "want"), &SimBattle::order_harvest);
	ClassDB::bind_method(D_METHOD("order_ferry", "ship", "from", "to"), &SimBattle::order_ferry);
	ClassDB::bind_method(D_METHOD("order_unload", "ship", "depot"), &SimBattle::order_unload);
	ClassDB::bind_method(D_METHOD("order_repair", "ship", "target"), &SimBattle::order_repair);
	ClassDB::bind_method(D_METHOD("set_cargo", "ship", "gas", "metal"), &SimBattle::set_cargo);
	ClassDB::bind_method(D_METHOD("order_recrew", "ship", "target"), &SimBattle::order_recrew);
	ClassDB::bind_method(D_METHOD("order_rescue", "ship", "target"), &SimBattle::order_rescue);
	ClassDB::bind_method(D_METHOD("order_tow", "ship", "target", "to", "origin"), &SimBattle::order_tow);
	ClassDB::bind_method(D_METHOD("order_refurbish", "ship", "target", "yard"), &SimBattle::order_refurbish);
	ClassDB::bind_method(D_METHOD("order_recycle", "ship", "target", "yard"), &SimBattle::order_recycle);
	ClassDB::bind_method(D_METHOD("order_build", "yard", "hull"), &SimBattle::order_build);
	ClassDB::bind_method(D_METHOD("cancel_build", "yard", "index"), &SimBattle::cancel_build);
	ClassDB::bind_method(D_METHOD("get_build_cost", "hull"), &SimBattle::get_build_cost);
	ClassDB::bind_method(D_METHOD("can_build", "yard", "hull"), &SimBattle::can_build);
	ClassDB::bind_method(D_METHOD("set_hold_fire", "ship", "on"), &SimBattle::set_hold_fire);
	ClassDB::bind_method(D_METHOD("get_ship_detections", "ship"), &SimBattle::get_ship_detections);
	ClassDB::bind_method(D_METHOD("get_sensor_reach", "ship"), &SimBattle::get_sensor_reach);
	ClassDB::bind_method(D_METHOD("get_ship_groups"), &SimBattle::get_ship_groups);
	ClassDB::bind_method(D_METHOD("get_relays", "origin"), &SimBattle::get_relays, DEFVAL(Vector3()));
	ClassDB::bind_method(D_METHOD("get_order_delay", "ship"), &SimBattle::get_order_delay);
	ClassDB::bind_method(D_METHOD("get_orders_in_flight", "ship"), &SimBattle::get_orders_in_flight);
	ClassDB::bind_method(D_METHOD("can_link_at", "ship", "position", "origin"), &SimBattle::can_link_at, DEFVAL(Vector3()));
	ClassDB::bind_method(D_METHOD("place_ship", "ship", "position", "rotation", "velocity", "origin"), &SimBattle::place_ship);
	ClassDB::bind_method(D_METHOD("get_uplinks"), &SimBattle::get_uplinks);
	ClassDB::bind_method(D_METHOD("get_asteroids", "origin"), &SimBattle::get_asteroids);
	ClassDB::bind_method(D_METHOD("get_nebulae", "origin"), &SimBattle::get_nebulae);
	ClassDB::bind_method(D_METHOD("get_ship_path", "ship", "origin"), &SimBattle::get_ship_path);
	ClassDB::bind_method(D_METHOD("get_side_status", "side"), &SimBattle::get_side_status);
	ClassDB::bind_method(D_METHOD("get_debris_near", "center", "half_extent", "max_count", "origin"), &SimBattle::get_debris_near);
	ClassDB::bind_method(D_METHOD("get_debris_total"), &SimBattle::get_debris_total);
	ClassDB::bind_method(D_METHOD("get_projectiles", "origin"), &SimBattle::get_projectiles);
	ClassDB::bind_method(D_METHOD("get_events", "origin"), &SimBattle::get_events);
	ClassDB::bind_method(D_METHOD("get_totals"), &SimBattle::get_totals);
	ClassDB::bind_method(D_METHOD("get_ship_aims"), &SimBattle::get_ship_aims);
	ClassDB::bind_method(D_METHOD("get_gun_dirs"), &SimBattle::get_gun_dirs);
	ClassDB::bind_method(D_METHOD("get_ship_orbits"), &SimBattle::get_ship_orbits);
	ClassDB::bind_method(D_METHOD("load_script", "name", "source"), &SimBattle::load_script);
	ClassDB::bind_method(D_METHOD("get_tracks", "side", "origin"), &SimBattle::get_tracks);
	ClassDB::bind_method(D_METHOD("set_run_cold", "ship", "cold"), &SimBattle::set_run_cold);
	ClassDB::bind_method(D_METHOD("set_emcon", "ship", "level"), &SimBattle::set_emcon);
	ClassDB::bind_method(D_METHOD("set_jamming", "ship", "on"), &SimBattle::set_jamming);
	ClassDB::bind_method(D_METHOD("set_g_limit", "ship", "limit"), &SimBattle::set_g_limit);
	ClassDB::bind_method(D_METHOD("set_ship_script", "ship", "name"), &SimBattle::set_ship_script);
	ClassDB::bind_method(D_METHOD("get_ship_script", "ship"), &SimBattle::get_ship_script);
	ClassDB::bind_method(D_METHOD("get_script_messages"), &SimBattle::get_script_messages);
	ClassDB::bind_method(D_METHOD("get_debris_awake"), &SimBattle::get_debris_awake);
}
