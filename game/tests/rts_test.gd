# Headless check of the RTS layer: class selection, control groups, hold fire, the attack
# order from the command bar, the event log and the unit script editor.
# godot --headless --path game --script res://tests/rts_test.gd
extends SceneTree

var _failed := false


func _check(ok: bool, what: String) -> void:
	print("RTS %s: %s" % ["ok  " if ok else "FAIL", what])
	_failed = _failed or not ok


# Orders travel the uplink and arrive after a delay: run the sim until the selection has them.
func _deliver(main) -> void:
	for t in 30 * 60:
		var waiting := false
		for i in main.selected:
			waiting = waiting or main.sim.get_orders_in_flight(i) > 0
		if not waiting:
			return
		main.sim.step()


func _initialize() -> void:
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	for i in 5:
		await process_frame
	main.paused = true

	# Fleet list: select every frigate of side 0.
	var frigate := -1
	for k in main.classes.size():
		if main.classes[k].role == "frigate":
			frigate = k
	main._select_class(frigate, false)
	var n_frig := 0
	for i in main.ship_classes.size():
		if main.ship_sides[i] == 0 and main.ship_classes[i] == frigate:
			n_frig += 1
	_check(main.selected.size() == n_frig and n_frig > 0, "class button selects all %d frigates" % n_frig)

	# Control groups: store, clear, recall.
	main._control_group(3, true)
	main.selected.clear()
	main._control_group(3, false)
	_check(main.selected.size() == n_frig, "Ctrl+3 then 3 brings the group back")

	# Hold fire toggles on the whole selection, and back.
	main._toggle_hold_fire()
	_deliver(main)
	var all_hold := true
	for i in main.selected:
		all_hold = all_hold and main.sim.get_ship_status(i).hold_fire
	_check(all_hold, "H sets hold fire on the selection")
	main._toggle_hold_fire()
	_deliver(main)
	_check(not main.sim.get_ship_status(main.selected.keys()[0]).hold_fire, "H again lifts it")

	# Attack from the command bar: pick mode, then a click on an enemy (god view so it is visible).
	main.god_view = true
	var enemy := -1
	for i in main.ship_sides.size():
		if main.ship_sides[i] == 1 and main.classes[main.ship_classes[i]].role == "frigate":
			enemy = i
			break
	# Jump the camera there (no smoothing), then let the view recentre on it.
	for k in 3:
		var p: Vector3 = main._ship_position(main.curr_xf, enemy)
		main.rig.focus_on(p, 4000.0)
		main.rig.focus = p
		main.rig.distance = 4000.0
		for i in 5:
			await process_frame
	if main._screen_pos(enemy) == null:
		_check(false, "enemy frigate on screen")
		quit(1)
		return
	main._on_command("attack")
	_check(main.pick_mode == "attack", "Attack button waits for a target")
	var click := InputEventMouseButton.new()
	click.button_index = MOUSE_BUTTON_LEFT
	click.pressed = true
	click.position = main._screen_pos(enemy)
	main._unhandled_input(click)
	_deliver(main)
	var attacking := 0
	for i in main.selected:
		if main.sim.get_ship_attack(i) == enemy:
			attacking += 1
	_check(main.pick_mode == "" and attacking == main.selected.size(), "click on the enemy: %d / %d ships attack it" % [attacking, main.selected.size()])
	_check(main.panel._log.size() > 0 and str(main.panel._log[-1][1]).contains("attacking"), "the order is in the event log")

	# Script editor: new script, edit, save, assign; a broken save keeps the old version.
	var name := "rts_test_tmp"
	var path := "res://data/scripts/%s.luau" % name
	main.editor.open()
	main.editor._new_name.text = name
	main.editor._new_script()
	_check(main.unit_scripts.has(name) and FileAccess.file_exists(path), "New creates %s.luau" % name)
	main.editor._code.text = "function think(me, world)\n\tlog('hello')\nend\n"
	main.editor._save()
	_check(main.editor._status.text.begins_with("Saved and reloaded"), "Save compiles and reloads")
	main.editor._assign()
	_check(main.sim.get_ship_script(main.selected.keys()[0]) == name, "Assign hands the selection to it")
	main.editor._code.text = "function think(me, world)\n\tif then\nend\n"
	main.editor._save()
	_check(main.editor._status.text.contains("does not compile"), "a compile error is shown")
	main.editor.close()
	DirAccess.remove_absolute(ProjectSettings.globalize_path(path))

	print("RTS PASS" if not _failed else "RTS FAILED")
	quit(1 if _failed else 0)
