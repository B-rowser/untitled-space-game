# Renders main.tscn and saves a screenshot to $SHOT (needs a display, e.g. xvfb-run).
# SHOT=shot.png godot --path game --rendering-driver opengl3 --script res://tests/shot.gd
# With DEMO=modules it selects a frigate, puts a few test shots into it and frames it.
extends SceneTree

func _initialize() -> void:
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	for i in 120:
		await process_frame
	if OS.get_environment("DEMO") == "modules":
		var ship := -1
		for i in main.ship_classes.size():
			if main.ship_sides[i] == 0 and main.classes[main.ship_classes[i]].role == "frigate":
				ship = i
				break
		main.selected = {ship: true}
		var p: Vector3 = main._ship_position(main.curr_xf, ship)
		main.rig.yaw = 2.4
		main.rig.pitch = -0.5
		main.rig.focus_on(p, 260.0)
		for i in 60:
			await process_frame
		var cam: Camera3D = main.rig.camera
		var offsets := [Vector3(10, 0, -55), Vector3(10, 0, -55), Vector3(-10, 0, -55), Vector3(0, 12, 30), Vector3(20, 0, 14)]
		for o in offsets:
			var q: Quaternion = main._ship_rotation(main.curr_xf, ship)
			var target: Vector3 = main._ship_position(main.curr_xf, ship) + Basis(q) * o
			main._test_shot(cam.unproject_position(target), main.TEST_SHOT)
		main.paused = true
		for i in 10:
			await process_frame
	if OS.get_environment("DEMO") == "strategic":
		# Side 0 cruises 300 km out; zoom out to see the map sphere and icons.
		for i in main.ship_classes.size():
			if main.ship_sides[i] == 0:
				var p: Vector3 = main._ship_position(main.curr_xf, i)
				main.sim.order_move(i, p + Vector3(300000, 0, 0), main.world_origin)
		for t in 30 * 25:
			main.sim.step()
		main.curr_xf = main.sim.get_ship_transforms(main.world_origin)
		main.prev_xf = main.curr_xf
		main.rig.yaw = 0.5
		main.rig.pitch = -0.5
		main.rig.focus_on(Vector3(0, 0, 0), 1.6e6)
		for i in 90:
			await process_frame
	if OS.get_environment("DEMO") == "battle":
		# Both fleets close to the middle; fast-forward 45 s, then watch.
		for i in main.ship_classes.size():
			var p: Vector3 = main._ship_position(main.curr_xf, i)
			var w: Vector3 = p + main.world_origin
			main.sim.order_move(i, Vector3(w.x, w.y, w.z * 0.15) - main.world_origin, main.world_origin)
		for t in 30 * 150:
			main.sim.step()
		main.curr_xf = main.sim.get_ship_transforms(main.world_origin)
		main.prev_xf = main.curr_xf
		main.rig.yaw = 0.9
		main.rig.pitch = -0.45
		main.rig.focus_on(Vector3(0, 0, -18000) - main.world_origin, 9000.0)
		main._refresh_debris()
		for i in 90:
			await process_frame
	if OS.get_environment("DEMO") == "rts":
		# Command layer: frigates selected as group 1, a few log lines, script editor open if EDITOR=1.
		for i in main.ship_classes.size():
			if main.ship_sides[i] == 0 and main.classes[main.ship_classes[i]].role in ["frigate", "corvette"]:
				main.selected[i] = true
		main._control_group(1, true)
		main._toggle_hold_fire()
		main.panel.log_event("Lost Corvette 12", CommandPanel.COL_BAD)
		main.panel.log_event("Destroyed enemy Frigate 51", CommandPanel.COL_GOOD)
		main.panel.log_event("Frigate 9 lost uplink: running its script", CommandPanel.COL_WARN)
		main._focus_selection()
		for i in 60:
			await process_frame
		if OS.get_environment("EDITOR") == "1":
			main.editor.open()
			for i in 10:
				await process_frame
	if OS.get_environment("DEMO") == "flank":
		# Run with SCENARIO=flank: fast-forward to the strike, then frame the enemy mothership.
		for t in 30 * 20:
			main.sim.step()
		main.curr_xf = main.sim.get_ship_transforms(main.world_origin)
		main.prev_xf = main.curr_xf
		main.rig.yaw = 2.6
		main.rig.pitch = -0.6
		main.rig.focus_on(main._ship_position(main.curr_xf, main.groups[1][0]), 30000.0)
		for i in 90:
			await process_frame
	if OS.get_environment("DEMO") == "tactical":
		# Tactical overlay: side 0's frigates selected and followed, fleets in contact, trails built up.
		for t in 30 * 50:
			main.sim.step()
		main.curr_xf = main.sim.get_ship_transforms(main.world_origin)
		main.prev_xf = main.curr_xf
		for i in main.ship_classes.size():
			if main.ship_sides[i] == 0 and main.classes[main.ship_classes[i]].role == "frigate" and main.ship_flags[i] != 3:
				main.selected[i] = true
		main.rig.yaw = float(OS.get_environment("YAW")) if OS.get_environment("YAW") != "" else 0.7
		main.rig.pitch = -0.75
		main.rig.focus_on(main._selection_centroid(), float(OS.get_environment("DIST")) if OS.get_environment("DIST") != "" else 90000.0)
		main.overlay.toggle_follow()
		main.time_scale = 8.0
		for i in 150:
			await process_frame
	print("totals=", main.sim.get_totals())
	print("ticks=", main.sim.get_tick(), " hash=", main.sim.get_state_hash())
	var img := root.get_texture().get_image()
	if img: img.save_png(OS.get_environment("SHOT"))
	quit()
