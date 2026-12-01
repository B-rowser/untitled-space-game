// Battle side of unit scripting: what a script sees, and applying the orders it gives.
//
// Until sensors (M1 step 5), a side's tracks are the enemy ships inside the sensor range of any
// of its living ships (a perfect fleet data link). Step 5 swaps this for real detection.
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
	lastScriptCost_ = 0;
	bool any = false;
	for (int i = 0; i < n; ++i)
		if (ships_[i].script >= 0 && !ships_[i].wrecked && (int)((tick_ + i) % every) == 0) any = true;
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
	std::vector<char> seen[2] = {std::vector<char>(n, 0), std::vector<char>(n, 0)};
	for (int j = 0; j < n; ++j) {
		if (!alive[j]) continue;
		for (int i = 0; i < n; ++i) {
			if (!alive[i] || ships_[i].side == ships_[j].side) continue;
			double dx = center[j].globalPosition.x - center[i].globalPosition.x;
			double dy = center[j].globalPosition.y - center[i].globalPosition.y;
			double dz = center[j].globalPosition.z - center[i].globalPosition.z;
			double r = ships_[i].sys.sensorRange;
			if (dx * dx + dy * dy + dz * dz <= r * r) {
				seen[ships_[i].side][j] = 1;
				break;
			}
		}
	}
	auto track = [&](int j, int from) {
		const HullDef& d = hulls_[ships_[j].hull];
		ScriptTrack t{};
		t.id = j;
		t.side = ships_[j].side;
		t.role = d.role.c_str();
		const Vec3& p = center[j].globalPosition;
		t.pos[0] = p.x;
		t.pos[1] = p.y;
		t.pos[2] = p.z;
		t.vel[0] = center[j].linearVelocity.x;
		t.vel[1] = center[j].linearVelocity.y;
		t.vel[2] = center[j].linearVelocity.z;
		const Vec3& q = center[from].globalPosition;
		t.dist = std::sqrt((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y) + (p.z - q.z) * (p.z - q.z));
		t.length = d.length;
		t.health = ships_[j].side == ships_[from].side ? ships_[j].sys.structure / d.structureHP : -1.0f;
		return t;
	};

	std::vector<ScriptTrack> tracks, friends;
	for (int i = 0; i < n; ++i) {
		Ship& s = ships_[i];
		if (s.script < 0 || !alive[i] || (int)((tick_ + i) % every) != 0) continue;
		const HullDef& def = hulls_[s.hull];
		tracks.clear();
		friends.clear();
		for (int j = 0; j < n; ++j) {
			if (j == i || !alive[j]) continue;
			if (ships_[j].side == s.side) friends.push_back(track(j, i));
			else if (seen[s.side][j]) tracks.push_back(track(j, i));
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
		me.turnShare = def.torque > 0 ? s.sys.torque / def.torque : 0;
		me.sensorRange = s.sys.sensorRange;
		float gunRange = 0;
		for (const ModuleDef& m : def.modules)
			if (m.type == ModuleType::Gun) gunRange = std::max(gunRange, m.range);
		me.gunRange = gunRange;
		me.cruiseSpeed = def.cruiseSpeed;
		me.length = def.length;
		me.guns = s.sys.gunsReady;
		me.hasOrder = s.playerOrder;
		me.fireAtWill = s.fireAtWill;
		me.time = time();
		me.tick = tick_;

		ScriptOrders o;
		std::string error;
		bool ok = scripts_->think(s.script, i, me, tracks, friends, o, error);
		lastScriptCost_ = std::max(lastScriptCost_, scripts_->lastCost());
		for (std::string& line : o.logs) scriptMessages_.push_back(ScriptMessage{i, false, std::move(line)});
		if (!ok) {
			scriptMessages_.push_back(ScriptMessage{i, true, error});
			continue;
		}
		if (!s.playerOrder) {  // the player's move order outranks the script's
			if (o.move) {
				s.hasTarget = true;
				s.target = Vec3{o.target[0], o.target[1], o.target[2]};
			} else if (o.stop) {
				s.hasTarget = false;
			}
		}
		if (o.attack >= 0) s.scriptAim = o.attack;
		if (o.fire >= 0) s.fireAtWill = o.fire == 1;
	}
}

}  // namespace usg
