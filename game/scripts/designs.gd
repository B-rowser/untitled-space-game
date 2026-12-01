## Loads the ship design files (res://data/ships/*.json) as {id: json text} for SimBattle.start().
## The sim core parses and validates them; Godot only ships the text across.
class_name Designs

const DIR := "res://data/ships"


static func load_all() -> Dictionary:
	var out := {}
	for f in DirAccess.get_files_at(DIR):
		if f.get_extension() == "json":
			out[f.get_basename()] = FileAccess.get_file_as_string(DIR.path_join(f))
	return out


const SCRIPT_DIR := "res://data/scripts"


## Unit scripts: {name: {"path": ..., "text": ..., "mtime": ...}} for every .luau file.
static func load_scripts() -> Dictionary:
	var out := {}
	for f in DirAccess.get_files_at(SCRIPT_DIR):
		if f.get_extension() == "luau":
			var path := SCRIPT_DIR.path_join(f)
			out[f.get_basename()] = {"path": path, "text": FileAccess.get_file_as_string(path), "mtime": FileAccess.get_modified_time(path)}
	return out
