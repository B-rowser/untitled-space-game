# Headless check of the economy in Godot: the E1 scenario, depot totals on the HUD, harvest and
# ferry orders from the keyboard and the command bar, and cargo on the ship panel.
# godot --headless --path game --script res://tests/econ_ui_test.gd
extends SceneTree

var _failed := false


func _check(ok: bool, what: String) -> void:
	print("ECON_UI %s: %s" % ["ok  " if ok else "FAIL", what])
	_failed = _failed or not ok


func _initialize() -> void:
	OS.set_environment("SCENARIO", "economy")
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	for i in 5:
		await process_frame
	main.paused = true
	var sim: SimBattle = main.sim

	var roles := {}
	for c in main.classes:
		roles[c.role] = true
	_check(roles.has("harvester") and roles.has("transport") and roles.has("drone"), "support hulls are loaded")
	var side: Dictionary = sim.get_side_status(0)
	_check(side.gas == 10000 and side.metal == 20000, "the mothership starts with 10 kt gas, 20 kt metal")
	for i in 10:
		await process_frame
	_check(main.panel._economy.text.contains("GAS") and main.panel._economy.text.contains("METAL"), "the HUD shows depot totals")

	# Harvest: V on group 1.
	main._control_group(1, false)
	var harvesters: Array = main.selected.keys()
	_check(harvesters.size() == 4, "group 1 is the 4 harvesters")
	var key := InputEventKey.new()
	key.keycode = KEY_J
	key.pressed = true
	main._unhandled_input(key)
	for t in 90:  # orders travel the uplink
		sim.step()
	var harvesting := 0
	for i in harvesters:
		if sim.get_ship_status(i).task == 1:
			harvesting += 1
	_check(harvesting == 4, "J: all four harvest")

	# Ferry from the command bar: drones (group 2) deliver to the flagship.
	var flagship := -1
	for i in main.ship_classes.size():
		if main.ship_sides[i] == 0 and main.classes[main.ship_classes[i]].role == "cruiser":
			flagship = i
	main._control_group(2, false)
	var carriers: Array = main.selected.keys()
	main._on_command("ferry")
	_check(main.pick_mode == "ferry", "Ferry button waits for a depot")
	main._order_ferry(flagship)
	main._set_pick_mode("")
	for t in 90:
		sim.step()
	var ferrying := 0
	for i in carriers:
		if sim.get_ship_status(i).task == 2:
			ferrying += 1
	_check(ferrying == carriers.size() and ferrying > 0, "%d carriers ferry to the flagship" % ferrying)

	# Run three minutes of sim: holds fill and the ship panel says so.
	for t in 30 * 180:
		sim.step()
	var cargo := 0
	for i in harvesters:
		var s: Dictionary = sim.get_ship_status(i)
		cargo += s.cargo_gas + s.cargo_metal
	var flag: Dictionary = sim.get_ship_status(flagship)
	_check(cargo > 0, "harvesters have %d t aboard after 3 minutes" % cargo)
	_check(flag.pool_gas + flag.pool_metal > 0, "the flagship's depot has %d t" % (flag.pool_gas + flag.pool_metal))
	main.selected.clear()
	main.selected[harvesters[0]] = true
	main._update_ship_panel()
	_check(main.hud._ship.text.contains("hold gas"), "the ship panel shows the hold")

	print("ECON_UI PASS" if not _failed else "ECON_UI FAILED")
	quit(1 if _failed else 0)
