// SimBattle: the Godot face of usg::Battle. Godot calls step() at a fixed 30 Hz, reads packed
// arrays of transforms to draw, and sends orders. No game rules live here.
#pragma once

#include <memory>

#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_float32_array.hpp>
#include <godot_cpp/variant/packed_int32_array.hpp>
#include <godot_cpp/variant/packed_vector3_array.hpp>
#include <godot_cpp/variant/vector3.hpp>

#include "usg/battle.h"

namespace godot {

class SimBattle : public RefCounted {
	GDCLASS(SimBattle, RefCounted)

public:
	SimBattle();
	~SimBattle() override;

	// settings: workers, seed, ships_per_side, debris_pieces, harvesters, transports, drones,
	// start_gas, start_metal (all optional).
	// designs: {id: json text}, one entry per hull design file. Returns "" or an error message.
	String start(const Dictionary& settings, const Dictionary& designs);
	void step();

	int64_t get_tick() const;
	double get_time() const;
	double get_tick_seconds() const;
	double get_last_step_ms() const;
	String get_state_hash() const;

	// Hull designs, smallest first: [{id, name, role, length, max_speed, mass, accel, turn_accel,
	// power_output, power_draw, structure, armour {face: mm}, hull_boxes (6 floats per box:
	// half xyz, centre xyz), centre_of_mass, modules [{type, name, half, at, hp, armour, power}]}]
	Array get_classes() const;
	int get_ship_count() const;
	PackedInt32Array get_ship_classes() const;
	PackedInt32Array get_ship_sides() const;
	// 7 floats per ship: x, y, z (relative to origin), quaternion x, y, z, w
	PackedFloat32Array get_ship_transforms(const Vector3& origin) const;
	PackedFloat32Array get_ship_velocities() const;  // 3 floats per ship

	// {destroyed, structure, structure_max, power_output, power_draw, accel, turn_share,
	//  sensor_range, guns_ready, mass_now, cargo_gas, cargo_metal, hold_capacity, pool_gas,
	//  pool_metal, depot_capacity, task (0 none, 1 harvest, 2 ferry, 3 unload), task_returning,
	//  task_dock, task_source, derelict, broken, crew, crew_max, salvage, module_hp (fraction),
	//  module_state (0 ok, 1 degraded, 2 destroyed, 3 unpowered), module_power (fraction)}
	Dictionary get_ship_status(int ship) const;
	// Per ship: 0 healthy, 1 damaged, 2 crippled (cannot move or no power), 3 derelict (disabled
	// hull, still drawn), 4 broken up (debris).
	PackedInt32Array get_ship_flags() const;
	// Test shot along a ray. Returns {ship (-1 on a miss), penetrated, face, structure_damage,
	// destroyed, modules [{name, damage, state}]}.
	Dictionary fire(const Vector3& from, const Vector3& dir, double damage, double penetration, const Vector3& origin);

	// Sensors. 8 floats per known track of `side`: ship, x, y, z (dead-reckoned to now, relative
	// to origin), age (s), fresh (0/1), bands (1 visual, 2 thermal, 4 radar, 8 lidar, 16 EM,
	// 32 grav, +64 when the class is known), error (m the position may be off).
	PackedFloat32Array get_tracks(int side, const Vector3& origin) const;
	void set_run_cold(int ship, bool cold);
	void set_emcon(int ship, int level);   // over the uplink (delayed); 0..3
	void set_jamming(int ship, bool on);   // over the uplink (delayed)
	void set_g_limit(int ship, double limit);  // burns kept to this many times the crew's g tolerance

	// Unit scripts (Luau). load_script returns "" or the compile error; the old version of a
	// script keeps running if the new one fails.
	String load_script(const String& name, const String& source);
	bool set_ship_script(int ship, const String& name);
	String get_ship_script(int ship) const;
	// Logs and errors from the last step: [{ship, error, text}]
	Array get_script_messages() const;

	void order_move(int ship, const Vector3& target, const Vector3& origin, double speed = 0.0);  // speed: m/s cap, 0 automatic
	void order_stop(int ship);
	void order_ram(int ship, int target);
	// Close on `target` and point every gun at it until it is gone or another order replaces this.
	void order_attack(int ship, int target);
	void order_hide(int ship);
	int get_ship_attack(int ship) const;
	// Economy (docs/economy.md). want: -1 anything, 0 gas, 1 metal. depot -1: nearest with room.
	void order_harvest(int ship, int want);
	void order_ferry(int ship, int from, int to);
	void order_unload(int ship, int depot);
	// Wrecks (docs/wrecks.md). yard -1: the nearest friendly yard (repair bay and depot).
	void order_repair(int ship, int target);
	void set_cargo(int ship, int64_t gas, int64_t metal);  // scenario setup
	void order_recrew(int ship, int target);
	void order_rescue(int ship, int target);
	void order_tow(int ship, int target, const Vector3& to, const Vector3& origin);
	void order_refurbish(int ship, int target, int yard);
	void order_recycle(int ship, int target, int yard);
	// Production (docs/economy.md). Build and cancel go over the uplink to the yard like other orders.
	void order_build(int yard, int hull);
	void cancel_build(int yard, int index);
	Dictionary get_build_cost(int hull) const;  // gas, metal, crew, seconds (at the reference rate)
	bool can_build(int yard, int hull) const;
	// Player hold fire: guns quiet (except at an attack target) whatever the ship's script says.
	void set_hold_fire(int ship, bool on);
	// Weapons (docs/weapons.md). Orders go over the uplink like the others; `type` is a module type
	// name ("shield", "gun", "engine", ...) or "" for the centre.
	void set_evade(int ship, bool on);
	void set_target_module(int ship, const String& type);
	void load_nuke(int ship);
	void launch_nuke(int ship, int target);
	// Missiles in flight: x, y, z, vx, vy, vz, side, nuclear (1/0), target, per missile.
	PackedFloat32Array get_missiles(const Vector3& origin) const;
	// Laser beams fired in the last step: from x, y, z, to x, y, z, hit (1/0), per beam.
	PackedFloat32Array get_beams(const Vector3& origin) const;
	// What `ship` sees itself (not through the uplink): 2 ints per enemy, ship index and bands
	// (1 visual, 2 thermal).
	PackedInt32Array get_ship_detections(int ship) const;
	// How far `ship` sees, in open space: {visual: [m per hull class], thermal_burn: m for a
	// frigate at full burn, thermal_cold: m for a frigate running cold, thermal_cruise: m for a
	// cruising frigate, uplink: m}.
	Dictionary get_sensor_reach(int ship) const;
	bool can_link_at(int ship, const Vector3& position, const Vector3& origin) const;
	Array get_relays(const Vector3& origin) const;  // {position, range, radius, holder (ship or -1), side (-1 none)}
	PackedInt32Array get_ship_groups() const;  // proximity group per ship (lowest member index; -1 gone)
	float get_order_delay(int ship) const;     // s an order sent now takes to reach it
	int get_orders_in_flight(int ship) const;
	// Scenario setup: put a ship at `position` (relative to origin) with a rotation and velocity.
	void place_ship(int ship, const Vector3& position, const Quaternion& rotation, const Vector3& velocity, const Vector3& origin);
	int get_ship_ram(int ship) const;
	// Per ship: uplink parent ship, -1 for the root (or a fighter-free root), -2 when cut off.
	PackedInt32Array get_uplinks() const;
	// {mothership, takeover, defeated, gas, metal, depot_capacity, cargo_gas, cargo_metal}
	Dictionary get_side_status(int side) const;
	// Map: 4 floats per asteroid / nebula (centre relative to origin, radius).
	PackedFloat32Array get_asteroids(const Vector3& origin) const;
	PackedFloat32Array get_nebulae(const Vector3& origin) const;
	// Remaining waypoints of a ship's course (empty without a move target).
	PackedVector3Array get_ship_path(int ship, const Vector3& origin) const;

	// 11 floats per piece: x, y, z (relative to origin), half extents x, y, z (radius for rocks),
	// quaternion x, y, z, w, kind (0 rock, 1 ship fragment, 2 wreck section). Awake pieces first.
	PackedFloat32Array get_debris_near(const Vector3& center, double half_extent, int max_count, const Vector3& origin);
	int get_debris_total() const;
	// 7 floats per round in flight: x, y, z (relative to origin), velocity x, y, z, side.
	PackedFloat32Array get_projectiles(const Vector3& origin) const;
	// Events from the last step: 6 floats each: type (0 bounce, 1 penetration, 2 destroyed,
	// 3 impact, 4 takeover, 5 defeated, 6 broken up),
	// x, y, z (relative to origin), size (m), ship.
	PackedFloat32Array get_events(const Vector3& origin) const;
	// {rounds, hits, penetrations, destroyed, derelicts, broken_up, crew_lost, wreck_pieces}
	Dictionary get_totals() const;
	PackedFloat32Array get_gun_dirs() const;  // every ship in order, every gun module in order: x y z, hull space
	PackedInt32Array get_ship_orbits() const;  // ship index each ship is circling, -1 for none
	PackedInt32Array get_ship_aims() const;  // ship index each ship's guns are on, -1 for none
	int get_debris_awake() const;

protected:
	static void _bind_methods();

private:
	std::unique_ptr<usg::Battle> battle_;
};

}  // namespace godot
