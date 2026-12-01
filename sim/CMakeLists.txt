# usg_sim: the deterministic simulation core. No Godot dependency, so it runs headless
# for tests, benchmarks, factory verification duels and (later) a dedicated server.
add_library(usg_sim STATIC
  src/physics_world.cpp
  src/debris_catalogue.cpp
  src/battle.cpp
)
target_include_directories(usg_sim PUBLIC include)
target_link_libraries(usg_sim PUBLIC box3d)
if(MSVC)
  target_compile_options(usg_sim PRIVATE /W4)
else()
  target_compile_options(usg_sim PRIVATE -Wall -Wextra)
endif()
