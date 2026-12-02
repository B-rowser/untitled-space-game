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
	return default_map


static func apply(main: Node, name: String) -> void:
	match name:
		"flank": flank(main)
		"economy": economy(main)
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
	main.panel.log_event("SCENARIO: the flank (group 1) is coasting cold into the cloud.", CommandPanel.COL_WARN)
	main.panel.log_event("Kill the enemy mothership. Its stern is thin and its big guns turn slowly.", CommandPanel.COL_WARN)
	main.panel.log_event("Your fleet (group 2) holds at home until you send it. The flank is out of uplink range until your mothership moves up.", CommandPanel.COL_WARN)


## Economy sandbox on the E1 map (docs/economy.md): home rocks to the east, a blind gas cloud to
## the west, a rich contested cloud in the middle. Harvesters (group 1) start gathering on their
## own; the flagship waits 30 km out with an empty depot, and the drones (group 2) can ferry to it.
static func economy(main: Node) -> void:
	var sim: SimBattle = main.sim
	var harvesters := []
	var drones := []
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
	main.panel.log_event("SCENARIO: economy. Harvesters (group 1) gather on their own: J harvest, Shift+J gas, Ctrl+J metal.", CommandPanel.COL_WARN)
	main.panel.log_event("The gas cloud to the west is blind: no sensors or uplink inside. Harvesters bring the gas out by themselves.", CommandPanel.COL_WARN)
	main.panel.log_event("Drones and the barge (group 2): B then click the flagship to ferry to it from the mothership.", CommandPanel.COL_WARN)
