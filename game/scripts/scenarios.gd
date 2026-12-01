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


static func apply(main: Node, name: String) -> void:
	match name:
		"flank": flank(main)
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
