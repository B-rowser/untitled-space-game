# Headless check of production in the game: the build panel for a yard, a queued frigate being
# built and joining the battle (drawn, selectable, taking orders), and cancelling a job.
# godot --headless --path game --script res://tests/build_test.gd
extends SceneTree

var _failed := false


func _check(ok: bool, what: String) -> void:
	print("BUILD %s: %s" % ["ok  " if ok else "FAIL", what])
	if not ok:
		_failed = true


func _frames(n: int) -> void:
	for i in n:
		await process_frame


## Run the game until `secs` of sim time have passed, or `done` says so.
func _run(main, secs: float, done := func(): return false) -> void:
	var until: float = main.sim.get_time() + secs
	main.paused = false
	main.time_scale = 16.0
	for k in 20000:
		if main.sim.get_time() >= until or done.call():
			break
		await process_frame
	main.paused = true
	main.time_scale = 1.0


func _initialize() -> void:
	OS.set_environment("SCENARIO", "economy")
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	await _frames(5)
	main.paused = true
	var sim: SimBattle = main.sim
	var mother: int = sim.get_side_status(0).mothership
	var frigate := -1
	var cruiser := -1
	var capital := -1
	for c in main.classes.size():
		match main.classes[c].role:
			"frigate": frigate = c
			"cruiser": cruiser = c
			"capital": capital = c

	# Selecting the mothership shows its build list: up to cruisers, never a capital ship.
	main.selected = {mother: true}
	main.builds._since = 1.0
	await _frames(3)
	var b: BuildPanel = main.builds
	_check(b.yard == mother and b._box.visible, "the mothership's build panel is shown")
	_check(b._hull_buttons.has(frigate) and b._hull_buttons.has(cruiser) and not b._hull_buttons.has(capital),
		"it lists frigates and cruisers, not capital ships")
	var cost: Dictionary = sim.get_build_cost(frigate)
	_check(cost.metal == 3080, "a frigate costs %d t metal, %d t gas, %d crew, %.0f s" % [cost.metal, cost.gas, cost.crew, cost.seconds])

	# Not a yard: no panel.
	for i in main.ship_sides.size():
		if main.ship_sides[i] == 0 and main.classes[main.ship_classes[i]].role == "frigate":
			main.selected = {i: true}
			break
	main.builds._since = 1.0
	await _frames(3)
	_check(not b._box.visible, "a frigate has no build panel")

	# Queue two frigates, then cancel the second.
	main.selected = {mother: true}
	main.builds._since = 1.0
	await _frames(3)
	var metal0: int = sim.get_ship_status(mother).pool_metal
	var n0: int = main.ship_classes.size()
	b.order(frigate, 2)
	await _run(main, sim.get_order_delay(mother) + 2.0)
	var q: Array = sim.get_ship_status(mother).build_queue
	_check(q.size() == 2 and q[0].paid, "two frigates queued, the first paid for")
	_check(sim.get_ship_status(mother).pool_metal <= metal0 - cost.metal, "metal taken from the depot")
	b.cancel(1)
	await _run(main, sim.get_order_delay(mother) + 1.0)
	_check(sim.get_ship_status(mother).build_queue.size() == 1, "the second job is cancelled")

	# The frigate is finished and joins the battle.
	await _run(main, cost.seconds + 10.0, func(): return main.ship_classes.size() > n0)
	var n: int = main.ship_classes.size()
	_check(n == n0 + 1, "the frigate joined the battle (%d ships, was %d)" % [n, n0])
	if n == n0 + 1:
		var nb := n - 1
		var frigates := 0
		for i in n:
			frigates += 1 if main.ship_classes[i] == frigate else 0
		_check(main.ship_classes[nb] == frigate and main.ship_sides[nb] == 0, "it is our frigate")
		_check(main.ship_slot.size() == n and main.class_meshes[frigate].multimesh.instance_count == frigates
			and main.markers.multimesh.instance_count == n, "it has a hull mesh slot and a marker")
		_check(main.curr_xf.size() == main.prev_xf.size(), "transforms line up")
		var d: float = main._ship_position(main.curr_xf, nb).distance_to(main._ship_position(main.curr_xf, mother))
		_check(d < 6000.0, "it appears beside the mothership (%.0f m)" % d)
		_check(sim.get_ship_script(nb) == "default", "it runs the default script (%s)" % sim.get_ship_script(nb))
		# It takes orders.
		main.selected = {nb: true}
		await _run(main, 1.0)
		var p0: Vector3 = main._ship_position(main.curr_xf, nb)
		var to: Vector3 = p0 + Vector3(3000, 0, 0)
		sim.order_move(nb, to, main.world_origin)
		await _run(main, sim.get_order_delay(nb) + 12.0)
		var moved: float = main._ship_position(main.curr_xf, nb).distance_to(p0)
		_check(moved > 300.0, "it takes a move order (moved %.0f m)" % moved)
		main.paused = false
		await _frames(10)
		main.paused = true
		_check(true, "drawing with the new ship runs")

	print("BUILD FAIL" if _failed else "BUILD PASS")
	quit(1 if _failed else 0)
