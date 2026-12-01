// A battle map: where things are in the 2000 km sphere. Loaded from game/data/maps/*.json.
// See docs/maps.md for the file format.
#pragma once

#include <string>
#include <vector>

#include "usg/physics_world.h"

namespace usg {

struct AsteroidDef {  // a big rock: solid, blocks line of sight, ships steer around it
	Vec3 center;
	double radius;  // m
};

struct NebulaDef {  // a gas cloud: hides ships inside or behind it
	Vec3 center;
	double radius;      // m
	float visual = 0.2f;   // sensor range factor across one radius of cloud, visual band
	float thermal = 0.5f;  // same for thermal
};

struct DebrisFieldDef {  // a box of small drifting rocks (the debris catalogue)
	Vec3 center;
	double half = 20000;  // m, half extent
	int pieces = 0;
};

struct MapDef {
	std::string name;
	Vec3 spawn[2];      // fleet centres
	Vec3 facing[2];     // the direction each fleet faces at the start (need not be unit)
	std::vector<AsteroidDef> asteroids;
	std::vector<NebulaDef> nebulae;
	std::vector<DebrisFieldDef> debris;
};

bool ParseMapDef(const std::string& text, MapDef& out, std::string& error);

}  // namespace usg
