# Headless check of the stealth controls and readouts: EMCON cycling (Shift+C and the button),
# jamming, the ship panel's signature and "spotted" lines, unknown-class blips drawn at their track
# position, and relay markers. Mechanics only.
# godot --headless --path game --script res://tests/stealth_test.gd
extends SceneTree

var _failed := false


func _check(ok: bool, what: String) -> void:
	print("STEALTH %s: %s" % ["ok  " if ok else "FAIL", what])
	if not ok:
		_failed = true


func _frames(n: int) -> void:
	for i in n:
		await process_frame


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


func _key(main, code: int, shift := false) -> void:
	var k := InputEventKey.new()
	k.keycode = code
	k.pressed = true
	k.shift_pressed = shift
	main._unhandled_input(k)


func _initialize() -> void:
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	await _frames(5)
	main.paused = true
	var sim: SimBattle = main.sim
	var cruiser := -1
	var frigate := -1
	for i in main.ship_sides.size():
		if main.ship_sides[i] != 0:
			continue
		var role: String = main.classes[main.ship_classes[i]].role
		if role == "cruiser" and cruiser < 0:
			cruiser = i
		if role == "frigate" and frigate < 0:
			frigate = i

	# EMCON: Shift+C steps the selection 1 -> 2; the order goes over the uplink.
	main.selected = {frigate: true}
	_check(sim.get_ship_status(frigate).emcon == 1, "ships start at EMCON 1")
	_key(main, KEY_C, true)
	await _run(main, sim.get_order_delay(frigate) + 0.5)
	_check(sim.get_ship_status(frigate).emcon == 2, "Shift+C: EMCON 2")
	main.panel.command.emit("emcon")
	main.panel.command.emit("emcon")
	await _run(main, sim.get_order_delay(frigate) + 0.5)
	_check(sim.get_ship_status(frigate).emcon == 0, "the EMCON button twice more wraps round to 0")
	main.panel._refresh_bar()
	_check(main.panel._bar_buttons["emcon"].text == "EMCON 0", "the button shows the level")
	_check(not main.panel._bar_buttons["jam"].visible, "no Jam button for a frigate")

	# Jamming: a cruiser has a jammer; it goes to EMCON 0 to jam.
	main.selected = {cruiser: true}
	main.panel._refresh_bar()
	_check(main.panel._bar_buttons["jam"].visible, "Jam button for a cruiser")
	main.toggle_jamming()
	await _run(main, sim.get_order_delay(cruiser) + 0.5)
	var st: Dictionary = sim.get_ship_status(cruiser)
	_check(st.jamming and st.emcon == 0, "the cruiser jams at EMCON 0")
	_check(st.sig_em >= 3.0 * st.jam_range - 1.0, "jamming is loud on EM (%.0f km)" % (st.sig_em / 1000.0))
	main.toggle_jamming()
	await _run(main, sim.get_order_delay(cruiser) + 0.5)
	st = sim.get_ship_status(cruiser)
	_check(not st.jamming and st.emcon == 1, "jamming off, back to EMCON 1")

	# The ship panel reads out the signature and whether the enemy has us.
	main._update_ship_panel()
	var text: String = main.hud._ship.text
	_check(text.contains("EMCON 1") and text.contains("enemy picks it up at: "), "the ship panel shows EMCON and the signature, loudest first")
	_check(text.contains("SPOTTED") or text.contains("not seen by the enemy"), "the ship panel says whether the enemy sees it")

	# An enemy seen only on heat is a blip of unknown class, drawn and picked at its track position.
	var enemy := -1
	for i in main.ship_sides.size():
		if main.ship_sides[i] == 1 and main.ship_flags[i] < 3:
			enemy = i
			break
	main.god_view = false
	var truth: Vector3 = main._ship_position(main.curr_xf, enemy)
	var guess: Vector3 = truth + Vector3(2500, 0, 0)
	main.seen[enemy] = [guess, true, 2, 3000.0]
	_check(not main.classified(enemy) and main.shown_position(enemy).distance_to(guess) < 1.0, "a heat-only contact is unclassified and shown at its track")
	main.seen[enemy] = [guess, true, 1 | 64, 20.0]
	_check(main.classified(enemy) and main.shown_position(enemy).distance_to(truth) < 1.0, "seen by eye: classified, drawn where it is")

	# Relays and blips draw in every overlay level without errors.
	for stage in 3:
		main.overlay.stage = stage
		await _frames(5)
	_check(sim.get_relays(main.world_origin).size() > 0, "the map has relays to draw (%d)" % sim.get_relays(main.world_origin).size())
	main.overlay.stage = 0

	print("STEALTH FAIL" if _failed else "STEALTH PASS")
	quit(1 if _failed else 0)
