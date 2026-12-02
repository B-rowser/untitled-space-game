# Headless check of wrecks in Godot (docs/wrecks.md): the salvage scenario leaves four derelicts,
# drawn and flagged as such; the wreck orders work from the keyboard and the command bar; the ship
# panel shows crew and the job.
# godot --headless --path game --script res://tests/wreck_ui_test.gd
extends SceneTree

var _failed := false


func _check(ok: bool, what: String) -> void:
	print("WRECK_UI %s: %s" % ["ok  " if ok else "FAIL", what])
	_failed = _failed or not ok


func _initialize() -> void:
	OS.set_environment("SCENARIO", "salvage")
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	for i in 5:
		await process_frame
	main.paused = true
	var sim: SimBattle = main.sim

	for t in 30:  # a sensor and uplink pass after the scenario moved ships around
		sim.step()
	var ours := []
	var theirs := []
	var flags: PackedInt32Array = sim.get_ship_flags()
	for i in flags.size():
		if flags[i] == 3:
			(ours if main.ship_sides[i] == 0 else theirs).append(i)
	_check(ours.size() == 2 and theirs.size() == 2, "the salvage scenario leaves 2 + 2 derelicts (%d, %d)" % [ours.size(), theirs.size()])
	if ours.is_empty() or theirs.is_empty():
		quit(1)
		return
	var st: Dictionary = sim.get_ship_status(ours[0])
	_check(st.derelict and st.crew > 0 and st.crew < st.crew_max, "a derelict has survivors aboard (%d of %d)" % [st.crew, st.crew_max])
	_check(main.wreck_report(ours[0]).contains("derelict"), "the wreck report says derelict")

	# Recrew our derelict with Mender 1: L, then pick it.
	main._control_group(1, false)
	var tenders: Array = main.selected.keys()
	_check(tenders.size() == 2, "group 1 is the two Menders")
	main.selected.clear()
	main.selected[tenders[0]] = true
	var key := InputEventKey.new()
	key.keycode = KEY_L
	key.pressed = true
	main._unhandled_input(key)
	_check(main.pick_mode == "recrew", "L waits for a wreck to recrew")
	main._order_wreck(main.pick_mode, ours[0])
	main._set_pick_mode("")
	for t in 90:  # orders travel the uplink
		sim.step()
	_check(sim.get_ship_status(tenders[0]).job == 2, "the Mender takes the recrew job")
	main._update_ship_panel()
	_check(main.hud._ship.text.contains("RECREWING") and main.hud._ship.text.contains("crew reserve"), "the ship panel shows the job and the reserve")

	# Refurbish an enemy derelict with Mender 2 from the command bar.
	main.selected.clear()
	main.selected[tenders[1]] = true
	main._on_command("refurbish")
	_check(main.pick_mode == "refurbish", "the Refurbish button waits for a wreck")
	main._order_wreck("refurbish", theirs[0])
	main._set_pick_mode("")
	for t in 90:
		sim.step()
	_check(sim.get_ship_status(tenders[1]).job == 5, "the second Mender goes to tow the enemy wreck in")

	# Five minutes on: our frigate is back in service, the enemy one is on its way or done.
	for t in 30 * 300:
		sim.step()
	var back: Dictionary = sim.get_ship_status(ours[0])
	_check(not back.derelict and sim.get_ship_sides()[ours[0]] == 0, "our recrewed frigate runs again")
	var cap: Dictionary = sim.get_ship_status(theirs[0])
	var t2: Dictionary = sim.get_ship_status(tenders[1])
	_check(t2.towing == theirs[0] or cap.yard_work == 1 or not cap.derelict, "the enemy wreck is in tow or at the yard")
	var totals: Dictionary = sim.get_totals()
	_check(totals.revived >= 1, "totals count revived ships (%d)" % totals.revived)

	print("WRECK_UI PASS" if not _failed else "WRECK_UI FAILED")
	quit(1 if _failed else 0)
