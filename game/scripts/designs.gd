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
