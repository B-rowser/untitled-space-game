# Headless check of tender.luau: in the salvage scenario the two Menders share the nearby
# derelicts out between them instead of both going for the same one.
# SCENARIO=salvage godot --headless --path game --script res://tests/tender_test.gd
extends SceneTree


func _initialize() -> void:
	OS.set_environment("SCENARIO", "salvage")
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	for i in 10:
		await process_frame
	main.time_scale = 8.0
	var menders: Array = main.groups[1]
	var targets := []
	for k in 2000:
		await process_frame
		targets = menders.map(func(t): return main.sim.get_ship_status(t).job_target)
		if main.sim.get_time() > 10.0 and not targets.has(-1):
			break
	var ok: bool = menders.size() == 2 and not targets.has(-1) and targets[0] != targets[1]
	print("TENDER %s: menders %s working on wrecks %s" % ["ok  " if ok else "FAIL", menders, targets])
	print("TENDER PASS" if ok else "TENDER FAIL")
	quit(0 if ok else 1)
