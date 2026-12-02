# Headless check of the Homeworld-style layers: the sensors view (Space) clusters ships into blobs
# and a click on one of ours selects it; event pings merge and count up; hits make a battle ping
# coloured by who is winning; health bars show for the selection.
# godot --headless --path game --script res://tests/sensors_test.gd
extends SceneTree

var _failed := false


func _check(ok: bool, what: String) -> void:
	print("SENSORS %s: %s" % ["ok  " if ok else "FAIL", what])
	if not ok:
		_failed = true


func _key(main, code: int) -> void:
	var k := InputEventKey.new()
	k.keycode = code
	k.pressed = true
	main._unhandled_input(k)


func _initialize() -> void:
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	for i in 5:
		await process_frame
	main.paused = true
	var sv: SensorsView = main.sensors

	# Space opens the sensors view: the camera pulls out and our fleet becomes blobs.
	var before: float = main.rig.distance
	_key(main, KEY_SPACE)
	_check(sv.active and main.paused, "Space opens the sensors view (and leaves pause alone)")
	for i in 40:
		await process_frame
	_check(main.rig.distance > before and main.rig.distance >= SensorsView.MIN_VIEW * 0.9, "camera pulled out to %.0f km" % (main.rig.distance / 1000.0))
	var ours := 0
	var ships_in_blobs := 0
	var target := -1
	for k in sv.blobs.size():
		if sv.blobs[k].side == 0:
			ours += 1
			ships_in_blobs += sv.blobs[k].ships.size()
			if target < 0 or sv.blobs[k].ships.size() > sv.blobs[target].ships.size():
				target = k
	var fleet := 0
	for i in main.ship_sides.size():
		if main.ship_sides[i] == 0 and main.ship_flags[i] < 3:
			fleet += 1
	_check(ours >= 1 and ours < fleet, "our %d ships make %d blob(s)" % [fleet, ours])
	_check(ships_in_blobs == fleet, "every ship of ours is in a blob (%d / %d)" % [ships_in_blobs, fleet])

	# Click our biggest blob: its ships are selected.
	main.selected.clear()
	var b: Dictionary = sv.blobs[target]
	var click := InputEventMouseButton.new()
	click.button_index = MOUSE_BUTTON_LEFT
	click.pressed = true
	click.position = main.rig.camera.unproject_position(b.centre)
	sv._unhandled_input(click)
	_check(main.selected.size() == b.ships.size(), "click selects the blob (%d / %d ships)" % [main.selected.size(), b.ships.size()])

	# Space again leaves and the camera comes back in.
	_key(main, KEY_SPACE)
	_check(not sv.active, "Space leaves the sensors view")
	_key(main, KEY_P)
	_check(not main.paused, "P toggles pause")
	_key(main, KEY_P)
	_check(main.paused, "P again pauses")

	# Pings: the same kind close together merges and counts up; a far one is separate.
	var pg: Pings = main.pings
	var n0: int = pg.active().size()
	var at: Vector3 = main._ship_position(main.curr_xf, main.selected.keys()[0])
	pg.ping(at, "contact", "contact: frigate")
	pg.ping(at + Vector3(1000, 0, 0), "contact", "contact: frigate")
	pg.ping(at + Vector3(200000, 0, 0), "contact", "contact: cruiser")
	var merged := -1
	for p in pg.active():
		if p.label == "contact: frigate":
			merged = p.count
	_check(pg.active().size() == n0 + 2 and merged == 2, "nearby pings merge (x%d), far ones do not" % merged)

	# Battle: hits on an enemy we see (god view) outweigh hits on us: winning.
	main.god_view = true
	var enemy := -1
	var friend: int = main.selected.keys()[0]
	for i in main.ship_sides.size():
		if main.ship_sides[i] == 1:
			enemy = i
			break
	for k in 10:
		pg.note_hit(at, enemy, 100.0)
	pg.note_hit(at, friend, 50.0)
	var bt: Array = pg.battles()
	_check(bt.size() == 1 and bt[0].good, "a battle ping, winning")
	for k in 10:
		pg.note_hit(at, friend, 300.0)
	bt = pg.battles()
	_check(bt.size() == 1 and not bt[0].good, "more damage taken: losing")

	# Health bars: one per selected ship.
	main.selected = {friend: true}
	for i in 3:
		await process_frame
	_check(main.overlay._bar_list.size() >= 1, "a health bar for the selected ship")

	print("SENSORS FAIL" if _failed else "SENSORS PASS")
	quit(1 if _failed else 0)
