#include <gdextension_interface.h>

#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/defs.hpp>
#include <godot_cpp/godot.hpp>

#include "sim_battle.h"

using namespace godot;

static void initialize_usg(ModuleInitializationLevel level) {
	if (level != MODULE_INITIALIZATION_LEVEL_SCENE) return;
	GDREGISTER_CLASS(SimBattle);
}

static void uninitialize_usg(ModuleInitializationLevel level) {
	(void)level;
}

extern "C" {
GDExtensionBool GDE_EXPORT usg_library_init(GDExtensionInterfaceGetProcAddress get_proc_address,
											 const GDExtensionClassLibraryPtr library,
											 GDExtensionInitialization* initialization) {
	GDExtensionBinding::InitObject init_obj(get_proc_address, library, initialization);
	init_obj.register_initializer(initialize_usg);
	init_obj.register_terminator(uninitialize_usg);
	init_obj.set_minimum_library_initialization_level(MODULE_INITIALIZATION_LEVEL_SCENE);
	return init_obj.init();
}
}
