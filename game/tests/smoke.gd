# Headless smoke test: loads the extension, runs 10 s of battle twice, checks determinism.
# godot --headless --path game --script res://tests/smoke.gd
extends SceneTree

func run_once() -> Dictionary:
	var sim := SimBattle.new()
	sim.start({"workers": 2, "seed": 7, "ships_per_side": 40, "debris_pieces": 50000})
	var t0 := Time.get_ticks_usec()
	for i in 300:
		sim.step()
	var ms := (Time.get_ticks_usec() - t0) / 1000.0 / 300.0
	var xf: PackedFloat32Array = sim.get_ship_transforms(Vector3.ZERO)
	var debris: PackedFloat32Array = sim.get_debris_near(Vector3.ZERO, 4000.0, 100000, Vector3.ZERO)
	return {"hash": sim.get_state_hash(), "ms": ms, "ships": sim.get_ship_count(),
		"floats": xf.size(), "debris_near": debris.size() / 4, "awake": sim.get_debris_awake()}

func _init() -> void:
	if not ClassDB.class_exists("SimBattle"):
		printerr("SMOKE FAIL: SimBattle class not registered (extension did not load)")
		quit(1)
		return
	var a := run_once()
	var b := run_once()
	print("SMOKE ships=%d transforms=%d debris_near=%d awake=%d tick_ms=%.2f hash=%s" % [a.ships, a.floats, a.debris_near, a.awake, a.ms, a.hash])
	if a.hash != b.hash:
		printerr("SMOKE FAIL: runs differ %s vs %s" % [a.hash, b.hash])
		quit(1)
		return
	if a.ships != 80 or a.floats != 80 * 7:
		printerr("SMOKE FAIL: unexpected ship data")
		quit(1)
		return
	print("SMOKE PASS")
	quit(0)
