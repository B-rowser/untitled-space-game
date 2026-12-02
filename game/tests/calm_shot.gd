# Before/after screenshots for the calm-UI pass: a scenario fast-forwarded, a selection, a set
# camera. SHOT=out.png SECS=300 SEL=1 (or SELCLASS=Halberd) DIST=60000 [GOD=1] [STAGE=n] [SENSORS=1] with SCENARIO set as usual.
# xvfb-run godot --path game --resolution 1920x1080 --script res://tests/calm_shot.gd
extends SceneTree

func _initialize() -> void:
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	for i in 30:
		await process_frame
	var secs := float(OS.get_environment("SECS")) if OS.get_environment("SECS") != "" else 30.0
	for t in int(secs * 30.0):
		main.sim.step()
		if t % 30 == 0:
			main._take_events()
	main.curr_xf = main.sim.get_ship_transforms(main.world_origin)
	main.prev_xf = main.curr_xf
	if OS.get_environment("GOD") == "1":
		main.god_view = true
	var sel := OS.get_environment("SEL")
	if sel != "":
		main._control_group(int(sel), false)
	var cls := OS.get_environment("SELCLASS")
	if cls != "":
		for k in main.classes.size():
			if main.classes[k].name == cls:
				main._select_class(k, false)
	root.get_viewport().warp_mouse(Vector2(5, 600))  # keep hover tags out of the picture
	if OS.get_environment("STAGE") != "" and "stage" in main.overlay:
		main.overlay.stage = int(OS.get_environment("STAGE"))
	main.rig.yaw = float(OS.get_environment("YAW")) if OS.get_environment("YAW") != "" else 0.7
	main.rig.pitch = -0.55
	var c: Vector3 = main._selection_centroid() if not main.selected.is_empty() else main.rig.focus
	main.rig.focus_on(c, float(OS.get_environment("DIST")) if OS.get_environment("DIST") != "" else 60000.0)
	if OS.get_environment("SENSORS") == "1":
		main.sensors.enter()
	for i in 150:
		await process_frame
	var img := root.get_viewport().get_texture().get_image()
	if img: img.save_png(OS.get_environment("SHOT"))
	print("SHOT ", OS.get_environment("SHOT"), " t=", main.sim.get_time())
	quit()
