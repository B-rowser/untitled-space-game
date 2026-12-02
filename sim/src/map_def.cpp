#include "usg/map_def.h"

#include <nlohmann/json.hpp>

namespace usg {

namespace {
using json = nlohmann::json;
Vec3 ReadPos(const json& j, const char* key) {
	const json& a = j.at(key);
	if (!a.is_array() || a.size() != 3) throw std::runtime_error(std::string("'") + key + "' must be [x, y, z] in metres");
	return Vec3{a[0].get<double>(), a[1].get<double>(), a[2].get<double>()};
}
}  // namespace

long long AsteroidMetal(double radius) { return (long long)(radius * 200.0); }

bool ParseMapDef(const std::string& text, MapDef& out, std::string& error) {
	try {
		json j = json::parse(text);
		MapDef m;
		m.name = j.value("name", "map");
		const json& sp = j.at("spawn");
		for (int s = 0; s < 2; ++s) {
			m.spawn[s] = ReadPos(sp.at(s), "at");
			m.facing[s] = sp.at(s).contains("facing") ? ReadPos(sp.at(s), "facing")
													   : Vec3{-m.spawn[s].x, -m.spawn[s].y, -m.spawn[s].z};
		}
		for (const json& a : j.value("asteroids", json::array())) {
			AsteroidDef d{ReadPos(a, "at"), a.at("radius").get<double>()};
			d.metal = a.value("metal_t", AsteroidMetal(d.radius));
			d.gas = a.value("gas_t", d.metal / 10);
			m.asteroids.push_back(d);
		}
		for (const json& n : j.value("nebulae", json::array())) {
			NebulaDef d{ReadPos(n, "at"), n.at("radius").get<double>()};
			d.visual = n.value("visual", d.visual);
			d.thermal = n.value("thermal", d.thermal);
			d.uplink = n.value("uplink", d.uplink);
			d.gas = n.value("gas", d.gas);
			m.nebulae.push_back(d);
		}
		for (const json& r : j.value("relays", json::array())) {
			RelayDef d{ReadPos(r, "at")};
			d.range = r.value("range", d.range);
			d.radius = r.value("radius", d.radius);
			m.relays.push_back(d);
		}
		for (const json& d : j.value("debris", json::array())) {
			DebrisFieldDef f{ReadPos(d, "at")};
			f.half = d.value("half", f.half);
			f.pieces = d.value("pieces", 0);
			m.debris.push_back(f);
		}
		out = std::move(m);
		return true;
	} catch (const std::exception& e) {
		error = e.what();
		return false;
	}
}

}  // namespace usg
