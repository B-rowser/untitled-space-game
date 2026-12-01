# Headless check of the 3D move widget: open it on a group, raise the target with Shift + mouse,
# confirm, and check the ships got orders at the new altitude and start climbing.
# godot --headless --path game --script res://tests/move_widget_test.gd
extends SceneTree

func _fail(msg: String) -> void:
	print("MOVE_WIDGET FAIL: ", msg)
	quit(1)


func _motion(main: Node, pos: Vector2, rel: Vector2) -> void:
	var ev := InputEventMouseMotion.new()
	ev.position = pos
	ev.relative = rel
	main.move_widget._unhandled_input(ev)


func _key(main: Node, key: Key, pressed: bool) -> void:
	var ev := InputEventKey.new()
	ev.keycode = key
	ev.pressed = pressed
	main.move_widget._unhandled_input(ev)


func _initialize() -> void:
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	for i in 5:
		await process_frame
	main.paused = true
	var group := []
	for i in main.ship_classes.size():
		if main.ship_sides[i] == 0 and group.size() < 5:
			group.append(i)
	for i in group:
		main.selected[i] = true
	var c: Vector3 = main._selection_centroid()
	main.rig.focus_on(c, 3000.0)
	for i in 30:
		await process_frame
	c = main._selection_centroid()  # the view may have recentred (floating origin)
	var cam: Camera3D = main.rig.camera
	var screen := cam.unproject_position(c + Vector3(800, 0, 0))

	main._order_move(screen)
	var w = main.move_widget
	if not w.active:
		return _fail("widget did not open")
	var flat: Vector3 = w._target
	if absf(flat.y - c.y) > 1.0 or Vector2(flat.x - c.x, flat.z - c.z).length() < 100.0:
		return _fail("plane target wrong: %s (centroid %s)" % [flat, c])

	_key(main, KEY_SHIFT, true)
	_motion(main, screen, Vector2(0, -100))   # mouse up: climb
	_key(main, KEY_SHIFT, false)
	var raised: Vector3 = w._target
	if raised.y - c.y < 500.0:
		return _fail("height did not rise: %s" % raised.y)
	if Vector2(raised.x - flat.x, raised.z - flat.z).length() > 1.0:
		return _fail("height mode moved the point sideways")
	await process_frame  # draws the widget once

	var esc := InputEventKey.new()
	esc.keycode = KEY_ESCAPE
	esc.pressed = true
	main.move_widget._unhandled_input(esc)
	if w.active:
		return _fail("Esc did not cancel")
	main._order_move(screen)
	_key(main, KEY_SHIFT, true)
	_motion(main, screen, Vector2(0, -100))
	_key(main, KEY_SHIFT, false)
	var click := InputEventMouseButton.new()
	click.button_index = MOUSE_BUTTON_LEFT
	click.pressed = true
	click.position = screen
	main.move_widget._unhandled_input(click)
	if w.active or w._orders.size() != group.size():
		return _fail("confirm did not issue %d orders (%d)" % [group.size(), w._orders.size()])

	var y0: float = main._selection_centroid().y
	main.paused = false
	for t in 30 * 8:
		main.sim.step()
	main.curr_xf = main.sim.get_ship_transforms(Vector3.ZERO)
	var y1: float = main._selection_centroid().y
	print("MOVE_WIDGET target=%s climb=%.0f m over 8 s" % [raised.round(), y1 - y0])
	if y1 - y0 < 50.0:
		return _fail("ships did not climb")
	print("MOVE_WIDGET PASS")
	quit()
