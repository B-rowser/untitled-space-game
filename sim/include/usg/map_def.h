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
	// Resources (tonnes) left to mine. Left out of the file: derived from the radius
	// (docs/economy.md).
	long long metal = 0, gas = 0;
};

struct NebulaDef {  // a gas cloud: hides ships inside or behind it
	Vec3 center;
	double radius;      // m
	float visual = 0.2f;   // sensor range factor across one radius of cloud, visual band
	float thermal = 0.5f;  // same for thermal
	float uplink = 1.0f;   // same for uplink reach (1: the cloud does not disturb the uplink)
	float gas = 0.0f;      // gas richness: scoops gather this share of their rate inside (0: none)
};

struct DebrisFieldDef {  // a box of small drifting rocks (the debris catalogue)
	Vec3 center;
	double half = 20000;  // m, half extent
	int pieces = 0;
};

struct RelayDef {  // a subspace relay: an objective that puts its holder's area next to the mothership
	Vec3 center;
	double range = 300000;  // m: ships this close to a held relay are on the uplink with no delay
	double radius = 5000;   // m: a ship with a working uplink this close holds it, if no enemy is
};

struct MapDef {
	std::string name;
	Vec3 spawn[2];      // fleet centres
	Vec3 facing[2];     // the direction each fleet faces at the start (need not be unit)
	std::vector<AsteroidDef> asteroids;
	std::vector<NebulaDef> nebulae;
	std::vector<DebrisFieldDef> debris;
	std::vector<RelayDef> relays;
};

// Default metal in an asteroid of this radius (m): 200 t a metre of radius, so a 2 km rock holds 400 kt.
long long AsteroidMetal(double radius);

bool ParseMapDef(const std::string& text, MapDef& out, std::string& error);

}  // namespace usg
