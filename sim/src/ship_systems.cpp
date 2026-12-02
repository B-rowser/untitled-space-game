#include "usg/ship_systems.h"

#include <algorithm>
#include <cmath>

namespace usg {

namespace {

constexpr float kStructureShareOnPenetration = 0.15f;  // of the shot's damage
constexpr float kStructureShareOnBounce = 0.05f;

// Slab test. Returns false on a miss. tEnter can be negative if the origin is inside.
bool RayBox(b3Vec3 o, b3Vec3 d, b3Vec3 center, b3Vec3 half, float& tEnter, float& tExit, int& enterAxis) {
	const float oc[3] = {o.x - center.x, o.y - center.y, o.z - center.z};
	const float dv[3] = {d.x, d.y, d.z};
	const float hv[3] = {half.x, half.y, half.z};
	tEnter = -INFINITY;
	tExit = INFINITY;
	enterAxis = -1;
	for (int a = 0; a < 3; ++a) {
		if (std::fabs(dv[a]) < 1e-12f) {
			if (oc[a] < -hv[a] || oc[a] > hv[a]) return false;
			continue;
		}
		float inv = 1.0f / dv[a];
		float t0 = (-hv[a] - oc[a]) * inv, t1 = (hv[a] - oc[a]) * inv;
		if (t0 > t1) std::swap(t0, t1);
		if (t0 > tEnter) {
			tEnter = t0;
			enterAxis = a;
		}
		tExit = std::min(tExit, t1);
		if (tEnter > tExit) return false;
	}
	return tExit >= 0;
}

int FaceFor(int axis, b3Vec3 d) {
	switch (axis) {
		case 0: return d.x < 0 ? kPort : kStarboard;  // moving toward -x enters through the +x (port) face
		case 1: return d.y < 0 ? kDorsal : kVentral;
		default: return d.z < 0 ? kBow : kStern;
	}
}

}  // namespace

float HealthFactor(float hp, float maxHp) {
	if (hp <= 0) return 0.0f;
	return hp <= 0.5f * maxHp ? 0.5f : 1.0f;
}

void ShipSystems::Reset(const HullDef& def) {
	hp.resize(def.modules.size());
	for (size_t i = 0; i < hp.size(); ++i) hp[i] = def.modules[i].hp;
	powerFraction.assign(def.modules.size(), 1.0f);
	state.assign(def.modules.size(), ModuleState::Ok);
	structure = def.structureHP;
	destroyed = false;
	Update(def);
}

void ShipSystems::Update(const HullDef& def) {
	const size_t n = def.modules.size();
	powerOutput = powerDraw = thrust = lateralThrust = torque = sensorRange = enginePower = uplinkRange = 0;
	radarRange = lidarRange = gravRange = jamRange = 0;
	holdCapacity = scoopRate = scoopRange = minerRate = minerRange = depotCapacity = depotRate = depotRange = 0;
	repairRate = repairRange = 0;
	gunsReady = 0;
	command = false;
	for (size_t i = 0; i < n; ++i) {
		const ModuleDef& m = def.modules[i];
		float h = destroyed ? 0.0f : HealthFactor(hp[i], m.hp);
		state[i] = h == 0 ? ModuleState::Destroyed : h < 1 ? ModuleState::Degraded : ModuleState::Ok;
		if (m.type == ModuleType::Reactor) {
			powerOutput += h * m.power;
			powerFraction[i] = h > 0 ? 1.0f : 0.0f;
		}
	}
	// Ration power: consumers in priority order (stable by index), each fed fully until it runs out.
	std::vector<int> order;
	order.reserve(n);
	for (size_t i = 0; i < n; ++i)
		if (def.modules[i].type != ModuleType::Reactor) order.push_back((int)i);
	std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return def.modules[a].priority < def.modules[b].priority; });
	if (cold) powerOutput *= kColdReactorShare;
	float available = powerOutput;
	for (int i : order) {
		const ModuleDef& m = def.modules[i];
		if (state[i] == ModuleState::Destroyed) {
			powerFraction[i] = 0;
			continue;
		}
		if (cold && (m.type == ModuleType::Engine || m.type == ModuleType::Gun)) {
			powerFraction[i] = 0;
			state[i] = ModuleState::Unpowered;
			continue;
		}
		powerDraw += m.power;
		float f = m.power <= 0 ? 1.0f : std::clamp(available / m.power, 0.0f, 1.0f);
		available = std::max(0.0f, available - m.power);
		powerFraction[i] = f;
		if (f == 0) state[i] = ModuleState::Unpowered;
	}
	for (size_t i = 0; i < n; ++i) {
		const ModuleDef& m = def.modules[i];
		float eff = (destroyed ? 0.0f : HealthFactor(hp[i], m.hp)) * powerFraction[i];
		switch (m.type) {
			case ModuleType::Engine:
				thrust += eff * m.thrust;
				enginePower += powerFraction[i] * m.power;
				break;
			case ModuleType::Thruster:
				lateralThrust += eff * kThrusterTranslationShare * m.thrust;
				torque += eff * m.thrust * b3Length(b3Sub(m.center, def.centerOfMass));
				break;
			case ModuleType::Sensor: {
				float& r = m.band == SensorBand::Radar ? radarRange : m.band == SensorBand::Lidar ? lidarRange
						 : m.band == SensorBand::Grav ? gravRange : sensorRange;
				r = std::max(r, eff * m.range);
				break;
			}
			case ModuleType::Jammer: jamRange = std::max(jamRange, eff * m.range); break;
			case ModuleType::Gun: gunsReady += eff > 0 ? 1 : 0; break;
			case ModuleType::Uplink:
				uplinkRange = std::max(uplinkRange, eff * m.range);
				if (m.command && eff > 0) command = true;
				break;
			// Storage needs no power: a hold or depot keeps what is in it while it is intact
			// (half when degraded). Scoops and rigs scale with health and power like guns.
			case ModuleType::Hold:
				holdCapacity += (destroyed ? 0.0f : HealthFactor(hp[i], m.hp)) * m.capacity;
				break;
			case ModuleType::Depot: {
				float h = destroyed ? 0.0f : HealthFactor(hp[i], m.hp);
				depotCapacity += h * m.capacity;
				depotRate += h * m.yield;
				if (h > 0) depotRange = std::max(depotRange, m.range);
				break;
			}
			case ModuleType::Scoop:
				scoopRate += eff * m.yield;
				if (eff > 0) scoopRange = std::max(scoopRange, m.range);
				break;
			case ModuleType::Miner:
				minerRate += eff * m.yield;
				if (eff > 0) minerRange = std::max(minerRange, m.range);
				break;
			case ModuleType::Repair:
				repairRate += eff * m.yield;
				if (eff > 0) repairRange = std::max(repairRange, m.range);
				break;
			default: break;
		}
	}
}

float RayHull(const HullDef& def, b3Vec3 o, b3Vec3 d, int* face) {
	float best = INFINITY;
	int bestFace = -1;
	for (const HullBox& b : def.boxes) {
		float t0, t1;
		int axis;
		if (!RayBox(o, d, b.center, b.half, t0, t1, axis)) continue;
		if (t0 < 0) {  // origin inside this box: treat as a hit at the origin
			t0 = 0;
		}
		if (t0 < best) {
			best = t0;
			bestFace = axis >= 0 ? FaceFor(axis, d) : kBow;
		}
	}
	if (face) *face = bestFace;
	return best == INFINITY ? -1.0f : best;
}

HitReport ResolveHit(const HullDef& def, ShipSystems& sys, b3Vec3 o, b3Vec3 d, const Shot& shot) {
	HitReport r;
	int face = -1;
	float tHull = RayHull(def, o, d, &face);
	if (tHull < 0) return r;  // a derelict still takes hits: they can break it up
	r.hitHull = true;
	r.face = face;
	r.t = tHull;
	float pen = shot.penetration - def.armour[face];
	if (pen <= 0) {
		r.structureDamage = kStructureShareOnBounce * shot.damage;
	} else {
		r.penetrated = true;
		r.structureDamage = kStructureShareOnPenetration * shot.damage;
		struct Cross {
			float t;
			int module;
		};
		std::vector<Cross> crossed;
		for (size_t i = 0; i < def.modules.size(); ++i) {
			const ModuleDef& m = def.modules[i];
			float t0, t1;
			int axis;
			if (RayBox(o, d, m.center, m.half, t0, t1, axis) && t1 >= tHull) crossed.push_back({std::max(t0, tHull), (int)i});
		}
		std::stable_sort(crossed.begin(), crossed.end(), [](const Cross& a, const Cross& b) { return a.t < b.t; });
		float remaining = shot.damage;
		float plating = 0;  // module armour already punched through
		for (const Cross& c : crossed) {
			const ModuleDef& m = def.modules[c.module];
			if (sys.hp[c.module] <= 0) continue;  // wreckage: nothing left to hurt
			float p = pen - def.internalShielding * (c.t - tHull) - plating - m.armour;
			if (p <= 0) break;
			plating += m.armour;
			float dmg = std::min(remaining, sys.hp[c.module]);
			sys.hp[c.module] -= dmg;
			remaining -= dmg;
			r.modules.push_back(c.module);
			r.moduleDamage.push_back(dmg);
			if (remaining <= 0) break;
		}
	}
	DamageStructure(def, sys, r.structureDamage, r);
	sys.Update(def);
	return r;
}

void DamageStructure(const HullDef& def, ShipSystems& sys, float damage, HitReport& r) {
	if (damage <= 0) return;
	const float floor = -kWreckIntegrity * def.structureHP;
	const float before = sys.structure;
	sys.structure = std::max(floor, sys.structure - damage);
	if (sys.structure <= 0 && !sys.destroyed) {
		sys.destroyed = true;
		r.shipDestroyed = true;
	}
	if (sys.structure <= floor && before > floor) r.shipBrokenUp = true;
}

}  // namespace usg
