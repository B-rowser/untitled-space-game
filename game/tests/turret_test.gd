# Headless check that ships fight with their hulls and turrets: a frigate sent at an enemy ends up
# circling it, its hull turns, its turrets swing, and they end up pointing at the target.
# godot --headless --path game --script res://tests/turret_test.gd
extends SceneTree

func _fail(msg: String) -> void:
	print("TURRET FAIL: ", msg)
	quit(1)


func _find(main: Node, side: int, role: String) -> int:
	for i in main.ship_classes.size():
		if main.ship_sides[i] == side and main.classes[main.ship_classes[i]].role == role:
			return i
	return -1


func _initialize() -> void:
	var main = load("res://main.tscn").instantiate()
	root.add_child(main)
	for i in 5:
		await process_frame
	main.paused = true
	var me := _find(main, 0, "frigate")
	var foe := _find(main, 1, "cruiser")
	# Above our mothership (in uplink reach, or the order never arrives), the enemy harmless.
	var spot: Vector3 = main._ship_position(main.curr_xf, _find(main, 0, "capital")) + Vector3(0, 30000, 0)
	main.sim.place_ship(me, spot, Quaternion.IDENTITY, Vector3.ZERO, main.world_origin)
	main.sim.place_ship(foe, spot + Vector3(2000, 1500, -7000), Quaternion.IDENTITY, Vector3.ZERO, main.world_origin)
	for i in main.ship_classes.size():
		if i != me:
			main.sim.set_hold_fire(i, true)   # nobody else interferes
	main.sim.set_ship_script(me, "")
	main.sim.set_ship_script(foe, "")
	for t in 60:
		main.sim.step()
	main.sim.order_attack(me, foe)
	var first_hull := Vector3.ZERO
	var hull_turn := 0.0
	var gun_turn := 0.0
	var first_gun := Vector3.ZERO
	for t in 30 * 90:
		main.sim.step()
		if t % 30 == 0:
			main.curr_xf = main.sim.get_ship_transforms(main.world_origin)
			var nose: Vector3 = main._ship_rotation(main.curr_xf, me) * Vector3(0, 0, 1)
			var gun: Vector3 = main._ship_rotation(main.curr_xf, me).inverse() * main.turrets.gun_direction(me, 0)
			if t == 0:
				first_hull = nose
				first_gun = gun
			hull_turn = maxf(hull_turn, rad_to_deg(nose.angle_to(first_hull)))
			gun_turn = maxf(gun_turn, rad_to_deg(gun.angle_to(first_gun)))
	main.curr_xf = main.sim.get_ship_transforms(main.world_origin)
	main.prev_xf = main.curr_xf
	if main.sim.get_ship_orbits()[me] != foe:
		var st: Dictionary = main.sim.get_ship_status(me)
		return _fail("the frigate is not circling its target: %.0f m off, attack target %d, linked %s, flags %d / %d" % [
			main._ship_position(main.curr_xf, me).distance_to(main._ship_position(main.curr_xf, foe)), st.attack_target, st.linked,
			main.sim.get_ship_flags()[me], main.sim.get_ship_flags()[foe]])
	if hull_turn < 30.0:
		return _fail("the hull only turned %.0f degrees" % hull_turn)
	if gun_turn < 5.0:
		return _fail("the first turret only moved %.0f degrees on its mount" % gun_turn)
	var to: Vector3 = (main._ship_position(main.curr_xf, foe) - main._ship_position(main.curr_xf, me)).normalized()
	var off := rad_to_deg(main.turrets.gun_direction(me, 0).angle_to(to))
	if off > 5.0:
		return _fail("the first turret points %.1f degrees off its target" % off)
	main.rig.focus_on(main._ship_position(main.curr_xf, me), 900.0)
	for i in 90:
		await process_frame
	if main.turrets.mounts_shown < 4:
		return _fail("turrets are not drawn close up (%d)" % main.turrets.mounts_shown)
	print("TURRET hull turned %.0f deg, turret moved %.0f deg, %.1f deg off target, %d mounts drawn" % [hull_turn, gun_turn, off, main.turrets.mounts_shown])
	print("TURRET PASS")
	quit()
