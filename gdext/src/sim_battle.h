// SimBattle: the Godot face of usg::Battle. Godot calls step() at a fixed 30 Hz, reads packed
// arrays of transforms to draw, and sends orders. No game rules live here.
#pragma once

#include <memory>

#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_float32_array.hpp>
#include <godot_cpp/variant/packed_int32_array.hpp>
#include <godot_cpp/variant/vector3.hpp>

#include "usg/battle.h"

namespace godot {

class SimBattle : public RefCounted {
	GDCLASS(SimBattle, RefCounted)

public:
	SimBattle();
	~SimBattle() override;

	// settings: workers, seed, ships_per_side, debris_pieces (all optional)
	void start(const Dictionary& settings);
	void step();

	int64_t get_tick() const;
	double get_time() const;
	double get_tick_seconds() const;
	double get_last_step_ms() const;
	String get_state_hash() const;

	Array get_classes() const;  // [{name, length, max_speed}]
	int get_ship_count() const;
	PackedInt32Array get_ship_classes() const;
	PackedInt32Array get_ship_sides() const;
	// 7 floats per ship: x, y, z (relative to origin), quaternion x, y, z, w
	PackedFloat32Array get_ship_transforms(const Vector3& origin) const;
	PackedFloat32Array get_ship_velocities() const;  // 3 floats per ship

	void order_move(int ship, const Vector3& target, const Vector3& origin);
	void order_stop(int ship);

	// 4 floats per piece: x, y, z (relative to origin), radius. Awake pieces first.
	PackedFloat32Array get_debris_near(const Vector3& center, double half_extent, int max_count, const Vector3& origin);
	int get_debris_total() const;
	int get_debris_awake() const;

protected:
	static void _bind_methods();

private:
	std::unique_ptr<usg::Battle> battle_;
};

}  // namespace godot
