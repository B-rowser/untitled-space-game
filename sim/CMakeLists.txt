# usg_sim: the deterministic simulation core. No Godot dependency, so it runs headless
# for tests, benchmarks, factory verification duels and (later) a dedicated server.
add_library(usg_sim STATIC
  src/physics_world.cpp
  src/debris_catalogue.cpp
  src/battle.cpp
  src/ship_design.cpp
  src/ship_systems.cpp
  src/battle_combat.cpp
  src/battle_missiles.cpp
  src/battle_evasion.cpp
  src/battle_scripts.cpp
  src/battle_sensors.cpp
  src/battle_collisions.cpp
  src/battle_uplink.cpp
  src/battle_cruise.cpp
  src/battle_flight.cpp
  src/map_def.cpp
  src/navigation.cpp
  src/battle_map.cpp
  src/battle_economy.cpp
  src/battle_production.cpp
  src/battle_activity.cpp
  src/battle_wrecks.cpp
  src/scripting.cpp
)
target_include_directories(usg_sim PUBLIC include)
target_link_libraries(usg_sim PUBLIC box3d PRIVATE nlohmann_json::nlohmann_json Luau.VM Luau.Compiler)
if(MSVC)
  target_compile_options(usg_sim PRIVATE /W4)
else()
  target_compile_options(usg_sim PRIVATE -Wall -Wextra)
endif()
