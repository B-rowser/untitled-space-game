# Headless check of the priority-one usability layer (after Homeworld 2 and 3): contextual right
# click, Ctrl-queued orders, stances, selection helpers, focus last event, time buttons, the move
# disc readouts and the box-select filter. Mechanics only; nothing here judges a fight.
# godot --headless --path game --script res://tests/orders_test.gd
extends SceneTree

var _failed := false


func _check(ok: bool, what: String) -> void:
	print("ORDERS %s: %s" % ["ok  " if ok else "FAIL", what])
	if not ok:
		_failed = true


func _key(main, code: int, shift := false) -> void:
	var k := InputEventKey.new()
	k.keycode = code
	k.pressed = true
	k.shift_pressed = shift
	main._unhandled_input(k)


func _frames(n: int) -> void:
	for i in n:
		await process_frame


## Run the game until `secs` of sim time have passed (orders take time to travel the uplink).
func _run(main, secs: float) -> void:
	var until: float = main.sim.get_time() + secs
	main.paused = false
	main.time_scale = 8.0
	for k in 3000:
		if main.sim.get_time() >= until:
			break
		await process_frame
	main.paused = true
	main.time_scale = 1.0


func _initialize() -> void:
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	await _frames(5)
	main.paused = true
	main.god_view = true
	await _frames(2)
	var q: OrderQueue = main.queue
	var sim: SimBattle = main.sim

	# Selection helpers. M: warships only, never the mothership or support hulls.
	main.select_military()
	var mother: int = sim.get_side_status(0).mothership
	var all_military: bool = not main.selected.is_empty()
	for i in main.selected:
		all_military = all_military and main.is_military(i)
	_check(all_military and not main.selected.has(mother), "M selects %d warships, not the mothership" % main.selected.size())

	# Box over the whole screen: warships only.
	main.selected.clear()
	main._on_selection_rect(Rect2(Vector2(-10, -10), Vector2(10000, 10000)), false)
	var boxed_ok := true
	for i in main.selected:
		boxed_ok = boxed_ok and main.is_military(i)
	_check(boxed_ok, "a drag box over everything keeps the %d warships" % main.selected.size())

	# Home selects the mothership.
	_key(main, KEY_HOME)
	_check(main.selected.size() == 1 and main.selected.has(mother), "Home selects the mothership")

	# Z: same class as the selection.
	main.select_military()
	var one: int = main.selected.keys()[0]
	main.selected = {one: true}
	main.select_same_class()
	var same := true
	for i in main.selected:
		same = same and main.ship_classes[i] == main.ship_classes[one]
	_check(main.selected.size() >= 1 and same, "Z selects the %d ships of the same class" % main.selected.size())

	# X: damaged only. Hit one ship with heavy test shots so it is damaged.
	main.select_military()
	var hurt: int = main.selected.keys()[0]
	var hp: Vector3 = main._ship_position(main.curr_xf, hurt)
	for k in 12:
		var from: Vector3 = hp + Vector3(0, 0, 3000)
		sim.fire(from, (hp - from).normalized(), 3000.0, 450.0, main.world_origin)
	main.ship_flags = sim.get_ship_flags()
	main.keep_damaged()
	_check(main.selected.has(hurt), "X keeps the damaged ship (%d left)" % main.selected.size())

	# Idle harvesters: the list only holds gatherers.
	var idle: Array = main.idle_harvesters()
	var gatherers := idle.all(func(i): return main._can_gather(i))
	_check(gatherers, "%d idle harvesters, all able to gather" % idle.size())

	# Contextual right click on a visible enemy: attack it.
	main.select_military()
	# Leave out the ship the test shots hurt: it may no longer take orders.
	var ships: Array = main.selected.keys().filter(func(i): return i != hurt and main.ship_flags[i] == 0)
	var enemy := -1
	for i in main.ship_sides.size():
		if main.ship_sides[i] == 1 and main.ship_flags[i] < 3:
			enemy = i
			break
	# Look at it so it is on screen.
	main.rig.focus_on(main._ship_position(main.curr_xf, enemy), 8000.0)
	await _frames(60)
	if main._screen_pos(enemy) == null:
		enemy = -1
	if enemy >= 0:
		var at: Vector2 = main._screen_pos(enemy)
		var c: Dictionary = q.context_at(at)
		_check(c.kind == "attack" and c.target == q._ship_at(at), "right click on an enemy means attack")
		q.right_click(at, false, false)
		var target: int = c.target
		print("uplink delay %.2f s" % sim.get_order_delay(ships[0]))
		await _run(main, sim.get_order_delay(ships[0]) + 1.0)
		_check(sim.get_ship_status(ships[0]).attack_target == target, "the selection attacks it")
	else:
		_check(false, "no enemy on screen to right click")

	# Right click on one of our ships outside the selection: move to it.
	var friend := -1
	for i in main.ship_sides.size():
		if main.ship_sides[i] == 0 and main.ship_flags[i] < 3 and not main.selected.has(i) and main._screen_pos(i) != null \
				and sim.get_ship_status(i).structure >= sim.get_ship_status(i).structure_max:
			friend = i
			break
	if friend >= 0:
		var c2: Dictionary = q.context_at(main._screen_pos(friend))
		_check(c2.kind in ["move_to", "repair"], "right click on a friend means %s" % c2.kind)

	# Ctrl-queued moves: the first goes out at once, the second waits.
	var ship: int = ships[0]
	main.selected = {ship: true}
	main.move_widget.forget(ship)
	sim.order_stop(ship)
	await _run(main, sim.get_order_delay(ship) + 0.5)   # idle before queuing
	var p0: Vector3 = main._ship_position(main.curr_xf, ship)
	var w1: Vector3 = p0 + Vector3(4000, 0, 0) + main.world_origin
	var w2: Vector3 = p0 + Vector3(4000, 0, 4000) + main.world_origin
	q.add(ship, {"kind": "move", "pos": w1})
	q.add(ship, {"kind": "move", "pos": w2})
	_check(q._current.has(ship) and q.pending(ship).size() == 1, "first waypoint sent, one queued")
	await _run(main, sim.get_order_delay(ship) + 0.3)
	_check(sim.get_ship_status(ship).player_order and q.pending(ship).size() == 1, "first waypoint under way, the second still waits")
	_check(q.last_point(ship).distance_to(w2 - main.world_origin) < 1.0, "the queue ends at the second waypoint")
	# The current move ends (stop stands in for arriving): the next waypoint goes out.
	sim.order_stop(ship)
	await _run(main, 2.0 * sim.get_order_delay(ship) + 1.5)
	_check(q.pending(ship).is_empty() and sim.get_ship_status(ship).player_order, "after the first ends the second goes out")
	# An order without Ctrl clears the queue.
	q.add(ship, {"kind": "move", "pos": w1})
	q.add(ship, {"kind": "move", "pos": w2})
	main.move_widget.forget(ship)   # what every direct order does (attack, move, stop...)
	_check(q.pending(ship).is_empty(), "a direct order clears the queue")

	# Queued move disc opens from the end of the queue.
	main.move_widget.forget(ship)
	sim.order_stop(ship)
	q.add(ship, {"kind": "move", "pos": w1})
	q.add(ship, {"kind": "move", "pos": w2})
	main.move_widget.begin(Vector2(400, 400), true)
	_check(main.move_widget.queued and main.move_widget._center.distance_to(w2 - main.world_origin) < 1.0, "Ctrl move disc starts at the last waypoint")
	main.move_widget.cancel()

	# Move disc readouts: an arrival time that grows with distance, and the asteroid check.
	main.move_widget._read_speeds()
	var e1: float = main.move_widget.eta(1000.0)
	var e2: float = main.move_widget.eta(20000.0)
	var e3: float = main.move_widget.eta(200000.0)
	_check(e1 > 0.0 and e2 > e1 and e3 > MoveWidget.CRUISE_SPOOL, "ETA 1 km %.0f s, 20 km %.0f s, 200 km %.0f s" % [e1, e2, e3])
	var rocks: PackedFloat32Array = sim.get_asteroids(Vector3.ZERO)
	if rocks.size() >= 4:
		var c3: Vector3 = Vector3(rocks[0], rocks[1], rocks[2]) - main.world_origin
		var r: float = rocks[3]
		var through: bool = main.move_widget.crosses_rock(c3 - Vector3(r * 3, 0, 0), c3 + Vector3(r * 3, 0, 0))
		var past: bool = main.move_widget.crosses_rock(c3 + Vector3(0, r * 5, -r * 3), c3 + Vector3(0, r * 5, r * 3))
		_check(through and not past, "a line through a rock warns, one past it does not")

	# Stances: a copy of the script with the stance in front; it compiles and runs.
	main.selected = {ship: true}
	_key(main, KEY_F5)
	_check(main.stance_of(ship) == "aggressive", "F5: aggressive (%s)" % sim.get_ship_script(ship))
	_key(main, KEY_F7)
	_check(main.stance_of(ship) == "evasive", "F7: evasive")
	main._cycle_stance()
	_check(main.stance_of(ship) == "neutral" and sim.get_ship_script(ship).find(":") < 0, "cycling comes back to neutral, the plain script")
	_key(main, KEY_F5)
	main.paused = false
	await _frames(20)
	main.paused = true
	_check(main.last_script_error < 0.0, "the stance script runs without errors")

	# Focus last event: the camera goes to the newest ping; again steps back.
	var a: Vector3 = main._ship_position(main.curr_xf, ship) + Vector3(50000, 0, 0)
	var b: Vector3 = a + Vector3(0, 0, 60000)
	main.pings.ping(a, "info", "first")
	main.pings.ping(b, "info", "second")
	_key(main, KEY_PERIOD)
	_check(main.rig._target_focus.distance_to(b) < 1.0, "period: camera to the latest event")
	_key(main, KEY_PERIOD)
	_check(main.rig._target_focus.distance_to(a) < 1.0, "period again: the one before")

	# Time buttons and nearly paused.
	main.hud.speed_chosen.emit(2.0)
	_check(not main.paused and main.time_scale == 2.0, "x2 button")
	_key(main, KEY_P, true)
	_check(main.time_scale == 0.05, "Shift+P: nearly paused")
	_key(main, KEY_P, true)
	_check(main.time_scale == 2.0, "Shift+P again: back to x2")
	main.hud.speed_chosen.emit(0.0)
	_check(main.paused, "pause button")

	# A control group entirely off screen: one press selects it and takes the camera there.
	main.groups[3] = [mother]
	main.rig.focus_on(main._ship_position(main.curr_xf, mother) + Vector3(0, 0, 400000), 5000.0)
	await _frames(60)
	_key(main, KEY_3)
	_check(main.selected.has(mother) and main.rig._target_focus.distance_to(main._ship_position(main.curr_xf, mother)) < 1.0, "an off-screen group is centred on the first press")

	print("ORDERS FAIL" if _failed else "ORDERS PASS")
	quit(1 if _failed else 0)
