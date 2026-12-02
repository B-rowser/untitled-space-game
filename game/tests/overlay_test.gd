# Headless check of the tactical overlay: camera follow (F and double click), sensor coverage
# toggle, ship tags, and that ships hold the spot the player sent them to.
# godot --headless --path game --script res://tests/overlay_test.gd
extends SceneTree

func _fail(msg: String) -> void:
	print("OVERLAY FAIL: ", msg)
	quit(1)


func _initialize() -> void:
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	for i in 5:
		await process_frame
	var ov: TacticalOverlay = main.overlay
	if ov == null:
		return _fail("no overlay")

	# A frigate of ours: select it and follow it with F.
	var ship := -1
	for i in main.ship_classes.size():
		if main.ship_sides[i] == 0 and main.classes[main.ship_classes[i]].role == "frigate":
			ship = i
			break
	main.selected = {ship: true}
	main.overlay.toggle_follow()
	if not ov.follow:
		return _fail("F did not start following")
	main.sim.order_move(ship, main._ship_position(main.curr_xf, ship) + Vector3(0, 0, 3000), main.world_origin)
	main.time_scale = 8.0
	for i in 120:
		await process_frame
	var gap: float = main.rig.focus.distance_to(main._ship_position(main.curr_xf, ship))
	if gap > 400.0:
		return _fail("camera fell behind the followed ship: %.0f m" % gap)
	main.rig.manual_pan.emit()
	if ov.follow:
		return _fail("panning did not stop following")

	# Double click on the ship's marker selects and follows that one ship.
	main.selected.clear()
	var sp: Vector2 = main.rig.camera.unproject_position(main._ship_position(main.curr_xf, ship))
	var dc := InputEventMouseButton.new()
	dc.button_index = MOUSE_BUTTON_LEFT
	dc.pressed = true
	dc.double_click = true
	dc.position = sp
	ov._unhandled_input(dc)
	if not (ov.follow and main.selected.has(ship)):
		return _fail("double click did not select and follow")

	# Right click on the ship opens its menu (not the move disc); Zoom to frames it.
	sp = main.rig.camera.unproject_position(main._ship_position(main.curr_xf, ship))
	var rc := InputEventMouseButton.new()
	rc.button_index = MOUSE_BUTTON_RIGHT
	rc.pressed = true
	rc.position = sp
	ov._unhandled_input(rc)
	if ov._menu == null or not ov._menu.visible or ov._menu_ship != ship:
		return _fail("right click on a ship did not open its menu")
	if main.move_widget.active:
		return _fail("right click on a ship opened the move disc")
	ov._on_menu(TacticalOverlay.MENU_ZOOM)
	ov._menu.hide()
	for i in 40:
		await process_frame
	if main.rig.distance > 3000.0:
		return _fail("Zoom to did not zoom in: %.0f m" % main.rig.distance)

	# Tags and sensor drawing show up for the selection; V toggles coverage.
	await process_frame
	if ov._used_labels == 0:
		return _fail("no ship tag drawn")
	var stage: int = ov.stage
	var key := InputEventKey.new()
	key.keycode = KEY_V
	key.pressed = true
	main._unhandled_input(key)
	if ov.stage == stage or not (ov.stage == 2 or stage == 2):
		return _fail("V did not toggle the sensor overlay")
	key.keycode = KEY_TAB
	var before: int = ov.stage
	main._unhandled_input(key)
	if ov.stage != (before + 1) % 3:
		return _fail("Tab did not step the overlay level")

	# After the move ends the ship holds that spot (default.luau) instead of wandering off.
	for i in 30 * 60:
		main.sim.step()
		if not main.sim.get_ship_status(ship).player_order:
			break
	var xf: PackedFloat32Array = main.sim.get_ship_transforms(main.world_origin)
	var at := Vector3(xf[ship * 7], xf[ship * 7 + 1], xf[ship * 7 + 2])
	for i in 30 * 20:
		main.sim.step()
	xf = main.sim.get_ship_transforms(main.world_origin)
	var later := Vector3(xf[ship * 7], xf[ship * 7 + 1], xf[ship * 7 + 2])
	var drift := at.distance_to(later)
	print("OVERLAY follow gap %.0f m, tags %d, drift after arrival %.0f m in 20 s" % [gap, ov._used_labels, drift])
	if drift > 600.0:
		return _fail("ship wandered %.0f m after arriving" % drift)
	print("OVERLAY PASS")
	quit()
