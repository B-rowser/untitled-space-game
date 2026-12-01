#include "sim_battle.h"

#include <cinttypes>
#include <cstdio>

#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

using namespace godot;

SimBattle::SimBattle() = default;
SimBattle::~SimBattle() = default;

void SimBattle::start(const Dictionary& s) {
	usg::Battle::Settings settings;
	settings.workers = (int)s.get("workers", settings.workers);
	settings.seed = (uint64_t)(int64_t)s.get("seed", (int64_t)settings.seed);
	settings.shipsPerSide = (int)s.get("ships_per_side", settings.shipsPerSide);
	settings.debrisPieces = (int)s.get("debris_pieces", settings.debrisPieces);
	battle_ = std::make_unique<usg::Battle>(settings);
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

Array SimBattle::get_classes() const {
	Array out;
	if (!battle_) return out;
	for (const usg::HullClass& c : battle_->classes()) {
		Dictionary d;
		d["name"] = String(c.name.c_str());
		d["length"] = c.length;
		d["max_speed"] = c.maxSpeed;
		out.push_back(d);
	}
	return out;
}

int SimBattle::get_ship_count() const { return battle_ ? battle_->shipCount() : 0; }

PackedInt32Array SimBattle::get_ship_classes() const {
	PackedInt32Array a;
	if (!battle_) return a;
	a.resize(battle_->shipCount());
	for (int i = 0; i < battle_->shipCount(); ++i) a.set(i, battle_->shipClass(i));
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

void SimBattle::order_move(int ship, const Vector3& target, const Vector3& origin) {
	ERR_FAIL_COND(!battle_);
	battle_->orderMove(ship, usg::Vec3{(double)target.x + origin.x, (double)target.y + origin.y, (double)target.z + origin.z});
}

void SimBattle::order_stop(int ship) {
	ERR_FAIL_COND(!battle_);
	battle_->orderStop(ship);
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
	std::vector<usg::Vec3> pos;
	std::vector<float> rad;
	battle_->debrisNear(box, pos, rad);
	int n = std::min<int>((int)pos.size(), max_count);
	a.resize(n * 4);
	float* w = a.ptrw();
	for (int i = 0; i < n; ++i) {
		w[i * 4 + 0] = (float)(pos[i].x - origin.x);
		w[i * 4 + 1] = (float)(pos[i].y - origin.y);
		w[i * 4 + 2] = (float)(pos[i].z - origin.z);
		w[i * 4 + 3] = rad[i];
	}
	return a;
}

int SimBattle::get_debris_total() const { return battle_ ? (int)battle_->debris().size() : 0; }
int SimBattle::get_debris_awake() const { return battle_ ? (int)battle_->debris().awakeIds().size() : 0; }

void SimBattle::_bind_methods() {
	ClassDB::bind_method(D_METHOD("start", "settings"), &SimBattle::start);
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
	ClassDB::bind_method(D_METHOD("order_move", "ship", "target", "origin"), &SimBattle::order_move);
	ClassDB::bind_method(D_METHOD("order_stop", "ship"), &SimBattle::order_stop);
	ClassDB::bind_method(D_METHOD("get_debris_near", "center", "half_extent", "max_count", "origin"), &SimBattle::get_debris_near);
	ClassDB::bind_method(D_METHOD("get_debris_total"), &SimBattle::get_debris_total);
	ClassDB::bind_method(D_METHOD("get_debris_awake"), &SimBattle::get_debris_awake);
}
