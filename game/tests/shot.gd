# Renders main.tscn for 240 frames and saves a screenshot to $SHOT (needs a display, e.g. xvfb-run).
# SHOT=shot.png godot --path game --rendering-driver opengl3 --script res://tests/shot.gd
extends SceneTree
func _initialize() -> void:
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	for i in 240:
		await process_frame
	print("ticks=", main.sim.get_tick(), " hash=", main.sim.get_state_hash())
	var img := root.get_texture().get_image()
	if img: img.save_png(OS.get_environment("SHOT"))
	quit()
