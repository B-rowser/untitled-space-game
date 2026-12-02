## Scenario setups on top of a started battle. Pick one with a user argument:
##   godot --path game -- --scenario=flank
## The same layout is played headless, with fixed orders, by tools/playtest_test.
class_name Scenarios

const SOUTH := Quaternion(Vector3.UP, PI)
const MOTHERSHIP := Vector3(40000, 0, 50000)      # enemy mothership, facing south
const FLANK_START := Vector3(110000, 0, -48000)   # the cloud's south edge


static func from_args() -> String:
	for a in OS.get_cmdline_user_args():
		if a.begins_with("--scenario="):
			return a.trim_prefix("--scenario=")
	return OS.get_environment("SCENARIO")


## Settings and map for a scenario, before the battle starts. Returns the map file to load.
static func configure(name: String, settings: Dictionary, default_map: String) -> String:
	match name:
		"economy":
			settings["ships_per_side"] = 20
			settings["harvesters"] = 4
			settings["transports"] = 1
			settings["drones"] = 2
			settings["start_gas"] = 10000
			settings["start_metal"] = 20000
			return "res://data/maps/e1.json"
		"salvage":
			settings["ships_per_side"] = 20
			settings["tenders"] = 2
			settings["harvesters"] = 1
			settings["start_metal"] = 30000
			settings["auto_fire"] = false
			return "res://data/maps/e1.json"
	return default_map


static func apply(main: Node, name: String) -> void:
	match name:
		"flank": flank(main)
		"economy": economy(main)
		"salvage": salvage(main)
		"": pass
		_: push_warning("Unknown scenario %s" % name)


## M1 playtest gate: four frigates (group 1) coast cold through the nebula's south edge. The enemy
## mothership holds north-west of the cloud with its screen in front; its frigates hunt whatever
## they see. Your fleet (group 2) waits at home. Win by killing the enemy mothership; its stern is
## thin and its big guns are slow to come round.
static func flank(main: Node) -> void:
	var sim: SimBattle = main.sim
	var flank_ships := []
	var home := []
	var k := 0
	for i in main.ship_classes.size():
		var role: String = main.classes[main.ship_classes[i]].role
		if main.ship_sides[i] == 1:
			if role == "capital":
				sim.place_ship(i, MOTHERSHIP, SOUTH, Vector3.ZERO, Vector3.ZERO)
			else:  # a spiral 12 km in front of the mothership
				var a := 2.399963 * k
				var r := 2500.0 + 300.0 * k
				sim.place_ship(i, MOTHERSHIP + Vector3(r * cos(a), 0, -12000 + r * sin(a) * 0.5), SOUTH, Vector3.ZERO, Vector3.ZERO)
				k += 1
			sim.set_ship_script(i, "default" if role == "frigate" else "capital")
		elif role == "frigate":
			var at := FLANK_START + Vector3((flank_ships.size() - 1.5) * 1200, 0, 0)
			sim.place_ship(i, at, Quaternion.IDENTITY, Vector3(0, 0, 100), Vector3.ZERO)
			sim.set_run_cold(i, true)
			sim.set_ship_script(i, "")
			flank_ships.append(i)
		else:
			sim.set_ship_script(i, "capital")  # hold at home until ordered
			home.append(i)
	sim.step()
	main.curr_xf = sim.get_ship_transforms(main.world_origin)
	main.prev_xf = main.curr_xf
	main.groups[1] = flank_ships
	main.groups[2] = home
	main.panel.log_event("SCENARIO: the flank (group 1) is coasting cold into the cloud.", CommandPanel.COL_WARN, true)
	main.panel.log_event("Kill the enemy mothership. Its stern is thin and its big guns turn slowly.", CommandPanel.COL_WARN, true)
	main.panel.log_event("Your fleet (group 2) holds at home until you send it. The flank is out of uplink range until your mothership moves up.", CommandPanel.COL_WARN, true)


## Economy sandbox on the E1 map (docs/economy.md): home rocks to the east, a blind gas cloud to
## the west, a rich contested cloud in the middle. Harvesters (group 1) start gathering on their
## own; the flagship waits 30 km out with an empty depot, and the drones (group 2) can ferry to it.
static func economy(main: Node) -> void:
	var sim: SimBattle = main.sim
	var harvesters := []
	var drones := []
	_spread_support(main)
	for i in main.ship_classes.size():
		if main.ship_sides[i] != 0:
			continue
		match main.classes[main.ship_classes[i]].role:
			"harvester": harvesters.append(i)
			"drone", "transport": drones.append(i)
			"cruiser": sim.place_ship(i, Vector3(0, 0, -90000), Quaternion.IDENTITY, Vector3.ZERO, main.world_origin)
	sim.step()
	main.curr_xf = sim.get_ship_transforms(main.world_origin)
	main.prev_xf = main.curr_xf
	main.groups[1] = harvesters
	main.groups[2] = drones
	main.panel.log_event("SCENARIO: economy. Harvesters (group 1) gather on their own: J harvest, Shift+J gas, Ctrl+J metal.", CommandPanel.COL_WARN, true)
	main.panel.log_event("The gas cloud to the west is blind: no sensors or uplink inside. Harvesters bring the gas out by themselves.", CommandPanel.COL_WARN, true)
	main.panel.log_event("Drones and the barge (group 2): B then click the flagship to ferry to it from the mothership.", CommandPanel.COL_WARN, true)


## Wrecks sandbox (docs/wrecks.md): after a skirmish near home, two of our frigates and two of the
## enemy's lie disabled 8 to 14 km out, with survivors aboard. The Menders (group 1) can repair (K),
## recrew or capture (L), rescue (Shift+L), and tow them to the mothership to refurbish (Y) or
## recycle (Shift+Y). Guns are off (auto fire) so the scene stays calm.
static func salvage(main: Node) -> void:
	var sim: SimBattle = main.sim
	var tenders := []
	var victims := []
	var mom := -1  # our capital ship (the uplink names the mothership only after the first pass)
	for i in main.ship_classes.size():
		if main.ship_sides[i] == 0 and main.classes[main.ship_classes[i]].role == "capital":
			mom = i
	var home: Vector3 = main._ship_position(sim.get_ship_transforms(main.world_origin), mom)
	for i in main.ship_classes.size():
		var role: String = main.classes[main.ship_classes[i]].role
		if main.ship_sides[i] == 0 and role == "tender":
			tenders.append(i)
		elif role == "frigate" and victims.filter(func(v): return main.ship_sides[v] == main.ship_sides[i]).size() < 2:
			victims.append(i)
	for k in victims.size():
		var at: Vector3 = home + Vector3(8000.0 + 2000.0 * k, 1500.0 * (k % 2), 4000.0 - 2500.0 * k)
		sim.place_ship(victims[k], at, Quaternion.IDENTITY, Vector3.ZERO, main.world_origin)
	for k in tenders.size():
		sim.place_ship(tenders[k], home + Vector3(4000, 0, 1500.0 * k), Quaternion.IDENTITY, Vector3.ZERO, main.world_origin)
		sim.set_cargo(tenders[k], 0, 3000)  # metal for field repairs
	sim.step()
	main.curr_xf = sim.get_ship_transforms(main.world_origin)
	# Disable each frigate with shots from above (stop at a derelict: no overkill).
	for v in victims:
		for n in 400:
			if sim.get_ship_status(v).destroyed:
				break
			var xf: PackedFloat32Array = sim.get_ship_transforms(main.world_origin)
			sim.fire(Vector3(xf[v * 7], xf[v * 7 + 1] + 2000, xf[v * 7 + 2]), Vector3.DOWN, 2000, 500, main.world_origin)
	sim.step()
	main.curr_xf = sim.get_ship_transforms(main.world_origin)
	main.prev_xf = main.curr_xf
	main.ship_flags = sim.get_ship_flags()
	main.ship_sides = sim.get_ship_sides()
	main.groups[1] = tenders
	main.panel.log_event("SCENARIO: salvage. Four frigates lie disabled east of home: two ours, two theirs (grey).", CommandPanel.COL_WARN, true)
	main.panel.log_event("Menders (group 1): K repair, L recrew or capture, Shift+L rescue survivors, then click a wreck.", CommandPanel.COL_WARN, true)
	main.panel.log_event("Y tows a wreck to the mothership to refurbish it; Shift+Y to recycle it for metal. Survivors die off: hurry.", CommandPanel.COL_WARN, true)


## The battle starts support ships in a tight row (400 m apart), and harvesters heading out
## crossed the barge and hit it in the first seconds. Spread each side's support ships out:
## 1.5 km apart in the row and alternately 800 m above and below it, keeping the row's middle.
static func _spread_support(main: Node) -> void:
	var sim: SimBattle = main.sim
	var xf: PackedFloat32Array = sim.get_ship_transforms(main.world_origin)
	for side in 2:
		var row := []
		for i in main.ship_classes.size():
			if main.ship_sides[i] == side and main.classes[main.ship_classes[i]].role in ["harvester", "transport", "drone"]:
				row.append(i)
		if row.size() < 2:
			continue
		var first: Vector3 = main._ship_position(xf, row[0])
		var last: Vector3 = main._ship_position(xf, row[-1])
		var mid := (first + last) * 0.5
		var along := (last - first).normalized()
		for k in row.size():
			var at: Vector3 = mid + along * 1500.0 * (k - (row.size() - 1) * 0.5) + Vector3(0, 800.0 if k % 2 == 0 else -800.0, 0)
			var rot: Quaternion = main._ship_rotation(xf, row[k])
			sim.place_ship(row[k], at, rot, Vector3.ZERO, main.world_origin)
