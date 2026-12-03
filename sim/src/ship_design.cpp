#include "usg/ship_design.h"

#include <algorithm>
#include <cmath>

#include <nlohmann/json.hpp>

namespace usg {

namespace {

using json = nlohmann::json;

constexpr const char* kTypeNames[] = {"reactor", "engine", "thruster", "sensor", "gun", "uplink", "hold", "scoop", "miner", "depot", "repair", "jammer", "shield", "life_support"};
constexpr const char* kBandNames[] = {"passive", "radar", "lidar", "grav"};
constexpr const char* kFaceNames[] = {"bow", "stern", "dorsal", "ventral", "port", "starboard"};
// thrusters and reactor first, then engines and uplink; shields before guns; life support first
constexpr int kDefaultPriority[] = {0, 1, 0, 2, 3, 1, 4, 3, 3, 4, 3, 3, 2, 0};
constexpr const char* kKindNames[] = {"cannon", "point_defence", "railgun", "laser", "plasma", "radiation", "missile", "em", "mass_driver"};
constexpr const char* kFamilyNames[] = {"energy", "kinetic", "missile"};

b3Vec3 ReadVec(const json& j, const char* key) {
	const json& a = j.at(key);
	if (!a.is_array() || a.size() != 3) throw std::runtime_error(std::string("'") + key + "' must be [x, y, z]");
	return b3Vec3{a[0].get<float>(), a[1].get<float>(), a[2].get<float>()};
}

void AddBox(float m, b3Vec3 half, b3Vec3 center, float& mass, b3Vec3& moment, std::vector<std::pair<float, std::pair<b3Vec3, b3Vec3>>>& parts) {
	mass += m;
	moment = b3Add(moment, b3MulSV(m, center));
	parts.push_back({m, {half, center}});
}

}  // namespace

const char* ModuleTypeName(ModuleType t) {
	return (int)t < (int)ModuleType::Count ? kTypeNames[(int)t] : "?";
}

const char* WeaponKindName(WeaponKind k) {
	return (int)k < (int)WeaponKind::Count ? kKindNames[(int)k] : "?";
}

Family WeaponFamily(WeaponKind k) {
	switch (k) {
		case WeaponKind::Laser:
		case WeaponKind::Plasma:
		case WeaponKind::Radiation:
		case WeaponKind::Em: return kEnergy;
		case WeaponKind::Missile: return kMissile;
		default: return kKinetic;
	}
}

const char* FaceName(int face) {
	return face >= 0 && face < kFaceCount ? kFaceNames[face] : "?";
}

bool ParseHullDef(const std::string& text, const std::string& id, HullDef& out, std::string& error) {
	try {
		json j = json::parse(text);
		HullDef d;
		d.id = id;
		d.name = j.at("name").get<std::string>();
		d.role = j.at("role").get<std::string>();
		d.length = j.at("length").get<float>();
		d.cruiseSpeed = j.at("cruise_speed").get<float>();
		d.structureHP = j.at("structure_hp").get<float>();
		d.structureDensity = j.at("structure_density").get<float>();
		d.internalShielding = j.value("internal_shielding", 1.0f);
		d.radarCrossSection = j.value("radar_cross_section", 1.0f);
		d.crew = j.value("crew", 0);
		d.berths = j.value("berths", 0);
		d.training = j.value("training", 0.0f);
		{
			// Fighters: one or two crew in acceleration couches, built for hard manoeuvres.
			float g = d.role == "fighter" ? 25.0f : d.role == "corvette" ? 4.0f : d.role == "capital" ? 2.5f : 3.0f;
			d.gTolerance = d.crew > 0 ? j.value("g_tolerance", g) : 0.0f;
			d.maxTurnRate = j.value("max_turn_rate", d.role == "fighter" ? 3.0f : 1.0f);
		}
		const json& arm = j.at("armour");
		for (int f = 0; f < kFaceCount; ++f) d.armour[f] = arm.at(kFaceNames[f]).get<float>();
		if (j.contains("arsenal")) {
			const json& a = j.at("arsenal");
			for (int f = 0; f < kFamilyCount; ++f) d.arsenal[f] = a.value(kFamilyNames[f], 0.0f);
		}
		for (const json& b : j.at("hull")) d.boxes.push_back(HullBox{ReadVec(b, "half"), ReadVec(b, "at")});
		if (d.boxes.empty()) throw std::runtime_error("hull needs at least one box");
		for (const json& mj : j.at("modules")) {
			ModuleDef m{};
			std::string type = mj.at("type").get<std::string>();
			int t = 0;
			while (t < (int)ModuleType::Count && type != kTypeNames[t]) ++t;
			if (t == (int)ModuleType::Count) throw std::runtime_error("unknown module type '" + type + "'");
			m.type = (ModuleType)t;
			m.name = mj.value("name", type);
			m.half = ReadVec(mj, "half");
			m.center = ReadVec(mj, "at");
			m.mass = mj.at("mass_t").get<float>() * 1000.0f;
			m.hp = mj.at("hp").get<float>();
			m.armour = mj.value("armour", 0.0f);
			m.power = mj.value("power_mw", 0.0f) * 1e6f;
			m.thrust = mj.value("thrust_kn", 0.0f) * 1000.0f;
			m.range = mj.value("range", 0.0f);
			m.priority = mj.value("priority", kDefaultPriority[t]);
			m.command = mj.value("command", false);
			m.capacity = mj.value("capacity_t", 0.0f);
			m.yield = mj.value("rate_t", 0.0f);
			if (m.type == ModuleType::Sensor) {
				std::string band = mj.value("band", std::string("passive"));
				int b = 0;
				while (b < 4 && band != kBandNames[b]) ++b;
				if (b == 4) throw std::runtime_error("unknown sensor band '" + band + "'");
				m.band = (SensorBand)b;
			}
			if (m.type == ModuleType::Gun) {
				m.damage = mj.at("damage").get<float>();
				m.penetration = mj.at("penetration").get<float>();
				m.rate = mj.at("rate").get<float>();
				m.muzzleVelocity = mj.at("muzzle_velocity").get<float>();
				m.spread = mj.value("spread_mrad", 2.0f) * 0.001f;
				m.traverse = mj.value("traverse_dps", 0.0f) * 0.017453293f;
				if (mj.contains("facing")) {
					b3Vec3 f = ReadVec(mj, "facing");
					if (b3Length(f) < 1e-3f) throw std::runtime_error("gun '" + m.name + "': facing has no direction");
					m.facing = b3Normalize(f);
				}
				m.arc = std::clamp(mj.value("arc_deg", 180.0f), 1.0f, 180.0f) * 0.017453293f;
				if (m.range <= 0) m.range = m.muzzleVelocity * 4.0f;
				std::string kind = mj.value("kind", std::string("cannon"));
				int k = 0;
				while (k < (int)WeaponKind::Count && kind != kKindNames[k]) ++k;
				if (k == (int)WeaponKind::Count) throw std::runtime_error("unknown weapon kind '" + kind + "'");
				m.kind = (WeaponKind)k;
				m.ammo = mj.value("ammo", 1.0f);
				m.lockTime = mj.value("lock_s", m.kind == WeaponKind::Laser ? 1.0f : 0.0f);
				m.splash = mj.value("splash", 0.0f);
				m.charge = mj.value("charge_s", 0.0f);
				m.missileAccel = mj.value("missile_accel", 0.0f);
				m.burn = mj.value("burn_s", 0.0f);
				m.missileHp = mj.value("missile_hp", 0.0f);
			}
			if (m.type == ModuleType::Shield) {
				m.capacity = mj.at("shield").get<float>();
				m.regen = mj.value("regen", 0.0f);
			}
			if (m.type == ModuleType::LifeSupport) d.crewed = true;
			if (mj.value("mirror", false)) {
				ModuleDef p = m, s = m;
				p.name += " P";
				s.name += " S";
				s.center.x = -s.center.x;
				s.facing.x = -s.facing.x;
				d.modules.push_back(p);
				d.modules.push_back(s);
			} else {
				d.modules.push_back(m);
			}
		}
		FinishHullDef(d);
		out = std::move(d);
		return true;
	} catch (const std::exception& e) {
		error = id + ": " + e.what();
		return false;
	}
}

void FinishHullDef(HullDef& d) {
	float mass = 0;
	b3Vec3 moment{0, 0, 0};
	std::vector<std::pair<float, std::pair<b3Vec3, b3Vec3>>> parts;
	for (const HullBox& b : d.boxes) {
		float vol = 8.0f * b.half.x * b.half.y * b.half.z;
		AddBox(vol * d.structureDensity, b.half, b.center, mass, moment, parts);
	}
	for (const ModuleDef& m : d.modules) AddBox(m.mass, m.half, m.center, mass, moment, parts);
	d.mass = mass;
	d.centerOfMass = b3MulSV(1.0f / mass, moment);

	// Solid boxes, moved to the centre of mass with the parallel axis theorem.
	double I[3][3] = {};
	for (auto& [m, hc] : parts) {
		b3Vec3 h = hc.first;
		b3Vec3 r = b3Sub(hc.second, d.centerOfMass);
		double own[3] = {m / 3.0 * (h.y * h.y + h.z * h.z), m / 3.0 * (h.x * h.x + h.z * h.z), m / 3.0 * (h.x * h.x + h.y * h.y)};
		double rv[3] = {r.x, r.y, r.z};
		double r2 = rv[0] * rv[0] + rv[1] * rv[1] + rv[2] * rv[2];
		for (int a = 0; a < 3; ++a)
			for (int b = 0; b < 3; ++b) I[a][b] += (a == b ? own[a] + m * r2 : 0.0) - m * rv[a] * rv[b];
	}
	d.inertia.cx = b3Vec3{(float)I[0][0], (float)I[1][0], (float)I[2][0]};
	d.inertia.cy = b3Vec3{(float)I[0][1], (float)I[1][1], (float)I[2][1]};
	d.inertia.cz = b3Vec3{(float)I[0][2], (float)I[1][2], (float)I[2][2]};

	d.fightRange = 0;
	float fire = 0;
	for (const ModuleDef& m : d.modules)
		if (AimedGun(m)) fire += m.damage * m.rate;
	for (const ModuleDef& r : d.modules) {
		if (!AimedGun(r)) continue;
		float reaching = 0;
		for (const ModuleDef& m : d.modules)
			if (AimedGun(m) && m.range >= r.range) reaching += m.damage * m.rate;
		if (reaching >= 0.6f * fire) d.fightRange = std::max(d.fightRange, r.range);
	}

	d.powerOutput = d.powerDraw = d.torque = d.lateralThrust = 0;
	float thrust = 0;
	for (const ModuleDef& m : d.modules) {
		if (m.type == ModuleType::Reactor) {
			d.powerOutput += m.power;
		} else {
			d.powerDraw += m.power;
		}
		if (m.type == ModuleType::Engine) thrust += m.thrust;
		if (m.type == ModuleType::Thruster) {
			d.torque += m.thrust * b3Length(b3Sub(m.center, d.centerOfMass));
			d.lateralThrust += kThrusterTranslationShare * m.thrust;
		}
	}
	d.accel = thrust / mass;
	float maxI = (float)std::max({I[0][0], I[1][1], I[2][2]});
	d.turnAccel = d.torque / maxI;
}

}  // namespace usg
