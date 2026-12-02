# Headless smoke test: loads the extension, runs 10 s of battle twice, checks determinism.
# godot --headless --path game --script res://tests/smoke.gd
extends SceneTree

func run_once() -> Dictionary:
	var sim := SimBattle.new()
	var err: String = sim.start({"workers": 2, "seed": 7, "ships_per_side": 40, "debris_pieces": 50000}, Designs.load_all())
	if err != "":
		printerr("SMOKE FAIL: ", err)
		return {}
	var t0 := Time.get_ticks_usec()
	for i in 300:
		sim.step()
	var ms := (Time.get_ticks_usec() - t0) / 1000.0 / 300.0
	var xf: PackedFloat32Array = sim.get_ship_transforms(Vector3.ZERO)
	# A test shot straight down onto ship 0 must hit it (ship 0 is the biggest hull).
	var shot: Dictionary = sim.fire(Vector3(xf[0], xf[1] + 3000.0, xf[2]), Vector3.DOWN, 300.0, 100.0, Vector3.ZERO)
	sim.step()
	var debris: PackedFloat32Array = sim.get_debris_near(Vector3.ZERO, 4000.0, 100000, Vector3.ZERO)
	return {"hash": sim.get_state_hash(), "ms": ms, "ships": sim.get_ship_count(),
		"floats": xf.size(), "shot_ship": shot.ship, "classes": sim.get_classes().size(), "debris_near": debris.size() / 11, "awake": sim.get_debris_awake()}

func _init() -> void:
	if not ClassDB.class_exists("SimBattle"):
		printerr("SMOKE FAIL: SimBattle class not registered (extension did not load)")
		quit(1)
		return
	var a := run_once()
	var b := run_once()
	if a.is_empty() or b.is_empty():
		quit(1)
		return
	print("SMOKE hulls=%d shot_ship=%d ships=%d transforms=%d debris_near=%d awake=%d tick_ms=%.2f hash=%s" % [a.classes, a.shot_ship, a.ships, a.floats, a.debris_near, a.awake, a.ms, a.hash])
	if a.hash != b.hash:
		printerr("SMOKE FAIL: runs differ %s vs %s" % [a.hash, b.hash])
		quit(1)
		return
	if a.ships != 80 or a.floats != 80 * 7 or a.classes != 9 or a.shot_ship != 0:  # 5 combat + 4 support hulls (tender)
		printerr("SMOKE FAIL: unexpected ship data")
		quit(1)
		return
	print("SMOKE PASS")
	quit(0)
