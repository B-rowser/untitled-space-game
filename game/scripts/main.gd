## Runs the C++ battle at a fixed 30 Hz and draws it with interpolation.
## Rules live in the sim core (SimBattle). This script only presents and forwards orders.
extends Node3D

const SIDE_COLORS := [Color("59d1ff"), Color("ff6a4d")]
const SELECTED_COLOR := Color("f4f7ff")
const MAX_STEPS_PER_FRAME := 4
const DEBRIS_MAX := 30000
const DEBRIS_REFRESH_TICKS := 3
const MODULE_COLORS := [Color(0.3, 1.0, 0.45), Color(1.0, 0.8, 0.2), Color(1.0, 0.25, 0.2), Color(0.45, 0.45, 0.5)]
const DERELICT_COLOR := Color(3.0, 3.0, 3.0)  # times the 0.2 tint: grey
const FLAG_TINT := [1.0, 0.8, 0.45, 0.2, 0.2]  # marker brightness: healthy, damaged, crippled, derelict, broken up
const TEST_SHOT := [300.0, 120.0]              # damage, penetration mm (T)
const HEAVY_SHOT := [3000.0, 450.0]            # Shift+T
const BIG_AABB := AABB(Vector3(-3e6, -3e6, -3e6), Vector3(6e6, 6e6, 6e6))
const MAP_FILE := "res://data/maps/m1.json"
const MAP_RADIUS := 1.0e6                       # m; the sim keeps orders inside this sphere
const STRATEGIC_DISTANCE := 60000.0             # camera distance beyond which ships are icons only
const REBASE_DISTANCE := 20000.0                # recentre the view when the focus is this far out
const REBASE_GRID := 10000.0                    # origin snaps to this grid (exact in 32-bit floats)

# Floating origin: Godot draws in 32-bit floats, so everything on screen is relative to
# world_origin, which follows the camera. The sim works in doubles and takes the origin on
# every call that passes positions.
var world_origin := Vector3.ZERO
var boundary: MeshInstance3D
var map_view: MapView
var stars: MeshInstance3D

var sim: SimBattle
var tick_seconds := 1.0 / 30.0
var accumulator := 0.0
var paused := false
var time_scale := 1.0

var classes: Array = []
var ship_classes: PackedInt32Array
var ship_sides: PackedInt32Array
var prev_xf := PackedFloat32Array()
var curr_xf := PackedFloat32Array()
var ship_slot := PackedInt32Array()   # ship index -> instance index within its class
var class_meshes: Array[MultiMeshInstance3D] = []
var markers: MultiMeshInstance3D
var debris_mm: MultiMeshInstance3D
var selected := {}                    # ship index -> true
var ship_flags := PackedInt32Array()
var ship_drawn := PackedByteArray()    # 1: the hull is on screen this frame (not in the fog, not broken up)
var turrets: TurretView                # gun mounts that yaw and pitch (turret_view.gd)
var module_mm: MultiMeshInstance3D     # module boxes of the one selected ship
var wreck_mm: MultiMeshInstance3D      # ship wreckage (sections and fragments)
var tracer_mm: MultiMeshInstance3D     # rounds in flight
var flash_mm: MultiMeshInstance3D      # hit and explosion flashes
var flashes: Array = []                # [position, size, age, life, color]
const TRACER_MAX := 4096
const FLASH_MAX := 512
var god_view := false                  # G: show every ship, not just what side 0 detects
var seen := {}                         # ship -> [position, fresh] from side 0's tracks
const GHOST_COLOR := Color(0.55, 0.45, 0.42)
const BLIP_COLOR := Color(1.0, 0.62, 0.3)   # a fresh contact of unknown class (heat, EM or grav only)
var unit_scripts := {}                 # name -> {path, text, mtime}
var script_check := 0.0
var last_script_error := -10.0
var uplink_lines: MeshInstance3D       # side 0's uplink chain (U toggles)
var show_uplinks := false            # off by default: the web of lines is noise most of the time
var groups := {}                       # control group 1..9 -> [ship indices]
var pick_mode := ""                    # "attack" or "ram": the next left click picks the target
var panel: CommandPanel                # command bar, fleet list, event log (command_panel.gd)
var editor: UnitScriptEditor               # in-game unit script editor (script_editor.gd)
var overlay: TacticalOverlay           # motion, sensors, fog of war, camera follow (tactical_overlay.gd)
var pings: Pings                       # world pings for events and battles (pings.gd)
var sensors: SensorsView               # Space: zoomed-out view with ship clusters as blobs (sensors_view.gd)
var queue: OrderQueue                  # contextual right click and Ctrl-queued orders (order_queue.gd)
var builds: BuildPanel                 # a yard's build list and queue (build_panel.gd)
var _speed_before_slow := 1.0          # Shift+P: the speed to go back to from nearly paused
var _idle_check := 0.0
var _home_pressed := -10.0             # Home twice quickly: select the mothership, then centre on it
var _emcon_sent := {}                  # ship -> EMCON level last ordered (orders take time to arrive)
var _last_fresh := {}                  # enemy ship -> sim time it was last seen fresh (contact pings)

@onready var rig: CameraRig = $CameraRig
@onready var hud: Hud = $Hud
@onready var move_widget: MoveWidget = $MoveWidget


func _ready() -> void:
	sim = SimBattle.new()
	var settings := {"workers": 4, "seed": 42, "ships_per_side": 40}
	var scenario := Scenarios.from_args()
	var map_file: String = Scenarios.configure(scenario, settings, MAP_FILE)
	var map_text := FileAccess.get_file_as_string(map_file)
	if map_text != "":
		settings["map"] = map_text
	else:
		push_warning("No map at %s; open space instead" % map_file)
		settings["debris_pieces"] = 200000
	var err: String = sim.start(settings, Designs.load_all())
	if err != "":
		push_error("Could not start the battle: " + err)
		return
	tick_seconds = sim.get_tick_seconds()
	classes = sim.get_classes()
	ship_classes = sim.get_ship_classes()
	ship_sides = sim.get_ship_sides()
	curr_xf = sim.get_ship_transforms(world_origin)
	prev_xf = curr_xf
	_build_environment()
	_build_ship_meshes()
	_build_markers()
	_load_unit_scripts()
	_build_effects()
	_build_debris()
	_build_module_overlay()
	turrets = TurretView.new()
	turrets.main = self
	add_child(turrets)
	turrets.build()
	hud.selection_finished.connect(_on_selection_rect)
	move_widget.main = self
	_build_boundary()
	map_view = MapView.new()
	map_view.main = self
	add_child(map_view)
	map_view.build()
	panel = CommandPanel.new()
	panel.main = self
	add_child(panel)
	panel.build()
	panel.command.connect(_on_command)
	panel.select_class.connect(_select_class)
	editor = UnitScriptEditor.new()
	editor.main = self
	add_child(editor)
	overlay = TacticalOverlay.new()
	overlay.main = self
	add_child(overlay)
	overlay.build()
	pings = Pings.new()
	pings.main = self
	add_child(pings)
	sensors = SensorsView.new()
	sensors.main = self
	add_child(sensors)
	queue = OrderQueue.new()
	queue.main = self
	add_child(queue)
	builds = BuildPanel.new()
	builds.main = self
	add_child(builds)
	hud.speed_chosen.connect(_on_speed)
	_focus_home()
	if scenario != "":
		Scenarios.apply(self, scenario)
		_control_group(1, false)
		_control_group(1, false)  # twice: focus it


func _process(delta: float) -> void:
	if classes.is_empty():
		return
	if not paused:
		accumulator += delta * time_scale
		var steps := 0
		while accumulator >= tick_seconds and steps < MAX_STEPS_PER_FRAME:
			prev_xf = curr_xf
			sim.step()
			curr_xf = sim.get_ship_transforms(world_origin)
			if curr_xf.size() != prev_xf.size():
				_grow_ships()
			_take_events()
			_take_script_messages()
			accumulator -= tick_seconds
			steps += 1
			if sim.get_tick() % DEBRIS_REFRESH_TICKS == 0:
				_refresh_debris()
		if steps == MAX_STEPS_PER_FRAME:
			accumulator = 0.0  # we are behind; drop time rather than spiral
	script_check += delta
	if script_check > 1.0:
		script_check = 0.0
		_reload_changed_scripts()
	_rebase_if_needed()
	ship_flags = sim.get_ship_flags()
	_read_tracks()
	_apply_zoom_level()
	for i in selected.keys():
		if ship_flags[i] >= 3:
			selected.erase(i)
	_draw_ships(clampf(accumulator / tick_seconds, 0.0, 1.0))
	_draw_tracers(clampf(accumulator / tick_seconds, 0.0, 1.0))
	_draw_flashes(delta)
	_draw_uplinks(clampf(accumulator / tick_seconds, 0.0, 1.0))
	_update_ship_panel()
	_idle_check -= delta
	if _idle_check <= 0.0:
		_idle_check = 1.0
		hud.set_idle_harvesters(idle_harvesters().size(), select_idle_harvesters)
	hud.set_stats({
		"tick": sim.get_tick(), "time": sim.get_time(), "step_ms": sim.get_last_step_ms(),
		"ships": sim.get_ship_count(), "selected": selected.size(),
		"debris": sim.get_debris_total(), "awake": sim.get_debris_awake(),
		"shown": debris_mm.multimesh.visible_instance_count + wreck_mm.multimesh.visible_instance_count,
		"paused": paused, "speed": time_scale, "totals": sim.get_totals(),
		"rounds": tracer_mm.multimesh.visible_instance_count, "god_view": god_view,
	})


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventKey and event.pressed and not event.echo:
		match event.keycode:
			KEY_SPACE: sensors.toggle()
			KEY_P when event.shift_pressed: _toggle_nearly_paused()
			KEY_P, KEY_PAUSE: paused = not paused
			KEY_EQUAL, KEY_KP_ADD: time_scale = minf(maxf(time_scale * 2.0, 0.25), 32.0)
			KEY_MINUS, KEY_KP_SUBTRACT: time_scale = maxf(time_scale * 0.5, 0.25) if time_scale > 0.25 else 0.05
			KEY_F: overlay.toggle_follow()
			KEY_V: overlay.stage = 0 if overlay.stage == 2 else 2
			KEY_TAB: overlay.stage = (overlay.stage + 1) % 3
			KEY_BACKSPACE: _toggle_hud()
			KEY_HOME: _select_mothership()
			KEY_PERIOD: focus_last_event()
			KEY_M: select_military(event.shift_pressed)
			KEY_I: select_idle_harvesters()
			KEY_X: keep_damaged()
			KEY_Z: select_same_class()
			KEY_F5: set_stance("aggressive")
			KEY_F6: set_stance("neutral")
			KEY_F7: set_stance("evasive")
			KEY_F1: hud.toggle_help()
			KEY_F3: hud.toggle_debug()
			KEY_G: god_view = not god_view
			KEY_C when event.shift_pressed: cycle_emcon()
			KEY_C:
				for i in selected:
					sim.set_run_cold(i, not sim.get_ship_status(i).cold)
			KEY_S when event.ctrl_pressed: _stop_selection()
			KEY_O:
				for i in selected:
					sim.order_hide(i)
			KEY_U: show_uplinks = not show_uplinks
			KEY_R: _order_ram(get_viewport().get_mouse_position())
			KEY_H: _toggle_hold_fire()
			KEY_F2: editor.toggle()
			KEY_ESCAPE:
				if pick_mode == "" and sensors.active:
					sensors.leave()
				_set_pick_mode("")
			KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9:
				_control_group(event.keycode - KEY_0, event.ctrl_pressed)
			KEY_J: _order_harvest(1 if event.ctrl_pressed else (0 if event.shift_pressed else -1))
			KEY_B: _set_pick_mode("ferry")
			KEY_N: _order_unload()
			KEY_K: _set_pick_mode("repair")
			KEY_L: _set_pick_mode("rescue" if event.shift_pressed else "recrew")
			KEY_Y: _set_pick_mode("recycle" if event.shift_pressed else "refurbish")
			KEY_T: _test_shot(get_viewport().get_mouse_position(), HEAVY_SHOT if event.shift_pressed else TEST_SHOT)
	elif event is InputEventMouseButton and event.pressed:
		if event.button_index == MOUSE_BUTTON_LEFT and pick_mode != "":
			if pick_mode == "attack":
				_order_attack(event.position)
			elif pick_mode == "ferry":
				_order_ferry(_friend_near(event.position))
			elif pick_mode in WRECK_ORDERS:
				_order_wreck(pick_mode, _wreck_near(event.position, pick_mode in ["repair", "recrew"]))
			else:
				_order_ram(event.position)
			_set_pick_mode("")
		elif event.button_index == MOUSE_BUTTON_LEFT and event.ctrl_pressed and _enemy_near(event.position) >= 0:
			_order_attack(event.position)
		elif event.button_index == MOUSE_BUTTON_LEFT:
			hud.begin_drag(event.position)
		elif event.button_index == MOUSE_BUTTON_RIGHT and pick_mode != "":
			_set_pick_mode("")
		elif event.button_index == MOUSE_BUTTON_RIGHT and not selected.is_empty():
			move_widget.begin(event.position, event.ctrl_pressed)
	elif event is InputEventMouseButton and not event.pressed and event.button_index == MOUSE_BUTTON_LEFT:
		hud.end_drag(event.position)
	elif event is InputEventMouseMotion:
		hud.update_drag(event.position)


# --- drawing -----------------------------------------------------------------------------

## Backspace: hide every screen panel and tag for a clean look at the battle.
func _toggle_hud() -> void:
	var on := not hud.visible
	hud.visible = on
	panel.visible = on
	pings.enabled = on
	overlay.show_tags = on


func _ship_position(xf: PackedFloat32Array, i: int) -> Vector3:
	return Vector3(xf[i * 7], xf[i * 7 + 1], xf[i * 7 + 2])


func _ship_rotation(xf: PackedFloat32Array, i: int) -> Quaternion:
	return Quaternion(xf[i * 7 + 3], xf[i * 7 + 4], xf[i * 7 + 5], xf[i * 7 + 6])


func _draw_ships(alpha: float) -> void:
	var n := ship_classes.size()
	ship_drawn.resize(n)
	for i in n:
		var p := _ship_position(prev_xf, i).lerp(_ship_position(curr_xf, i), alpha)
		var q := _ship_rotation(prev_xf, i).slerp(_ship_rotation(curr_xf, i), alpha)
		var xf := Transform3D(Basis(q), p)
		var gone := i < ship_flags.size() and ship_flags[i] == 4
		var derelict := i < ship_flags.size() and ship_flags[i] == 3
		# Fog of war: an enemy is drawn only while side 0 detects it; a lost track is a ghost marker.
		# Derelicts are inert wrecks and always drawn, like debris (docs/wrecks.md).
		var hidden: bool = not god_view and not derelict and ship_sides[i] != 0 and not (seen.has(i) and seen[i][1] and (seen[i][2] & 64) != 0)
		var ghost: bool = hidden and seen.has(i) and not gone   # a lost track, or a blip of unknown class
		var blip: bool = ghost and seen[i][1]
		if gone or hidden:
			xf = Transform3D(Basis().scaled(Vector3.ZERO), p)  # broken up: the wreckage is debris now
		ship_drawn[i] = 0 if gone or hidden else 1
		class_meshes[ship_classes[i]].multimesh.set_instance_transform(ship_slot[i], xf)
		# Markers are fixed-size billboards, which ignore scale, so park unseen markers beyond the far plane.
		var mp: Vector3 = p
		if ghost:
			mp = seen[i][0]
		elif gone or hidden:
			mp = Vector3(0, -1e9, 0)
		markers.multimesh.set_instance_transform(i, Transform3D(Basis(), mp))
		var col: Color = SELECTED_COLOR if selected.has(i) else (DERELICT_COLOR if derelict else SIDE_COLORS[ship_sides[i]])
		var tint: float = FLAG_TINT[ship_flags[i]] if i < ship_flags.size() else 1.0
		if blip:
			col = BLIP_COLOR
		elif ghost:
			col = GHOST_COLOR
		markers.multimesh.set_instance_color(i, Color(col.r * tint, col.g * tint, col.b * tint))
	_draw_modules(alpha)


func _draw_modules(alpha: float) -> void:
	var mm := module_mm.multimesh
	if selected.size() != 1:
		mm.visible_instance_count = 0
		return
	var i: int = selected.keys()[0]
	var mods: Array = classes[ship_classes[i]].modules
	if mm.instance_count < mods.size():
		mm.instance_count = mods.size()
	var p := _ship_position(prev_xf, i).lerp(_ship_position(curr_xf, i), alpha)
	var q := _ship_rotation(prev_xf, i).slerp(_ship_rotation(curr_xf, i), alpha)
	var ship_xf := Transform3D(Basis(q), p)
	var status: Dictionary = sim.get_ship_status(i)
	var states: PackedInt32Array = status.module_state
	for k in mods.size():
		var m: Dictionary = mods[k]
		var local := Transform3D(Basis().scaled(m.half * 2.0), m.at)
		mm.set_instance_transform(k, ship_xf * local)
		mm.set_instance_color(k, MODULE_COLORS[states[k]])
	mm.visible_instance_count = mods.size()


func _refresh_debris() -> void:
	var half := clampf(rig.distance * 0.8, 600.0, 5000.0)
	var d: PackedFloat32Array = sim.get_debris_near(rig.focus, half, DEBRIS_MAX, world_origin)
	var n := d.size() / 11
	var rocks := debris_mm.multimesh
	var wreck := wreck_mm.multimesh
	var nr := 0
	var nw := 0
	for i in n:
		var o := i * 11
		var basis := Basis(Quaternion(d[o + 6], d[o + 7], d[o + 8], d[o + 9])).scaled_local(Vector3(d[o + 3], d[o + 4], d[o + 5]))
		var xf := Transform3D(basis, Vector3(d[o], d[o + 1], d[o + 2]))
		if d[o + 10] == 0.0:
			rocks.set_instance_transform(nr, xf)
			nr += 1
		elif nw < wreck.instance_count:
			wreck.set_instance_transform(nw, xf)
			nw += 1
	rocks.visible_instance_count = nr
	wreck.visible_instance_count = nw


# --- unit scripts --------------------------------------------------------------------------

func _load_unit_scripts() -> void:
	# Every ship runs the script named after its role if there is one, else default.luau.
	unit_scripts = Designs.load_scripts()
	for name in unit_scripts:
		var err: String = sim.load_script(name, unit_scripts[name].text)
		if err != "":
			push_error("Unit script %s: %s" % [name, err])
	for i in ship_classes.size():
		var role: String = classes[ship_classes[i]].role
		sim.set_ship_script(i, role if unit_scripts.has(role) else "default")


func _reload_changed_scripts() -> void:
	var now := Designs.load_scripts()
	var added := false
	for name in now:
		if unit_scripts.has(name) and unit_scripts[name].mtime == now[name].mtime:
			continue
		added = added or not unit_scripts.has(name)
		var err: String = sim.load_script(name, now[name].text)
		unit_scripts[name] = now[name]
		if err == "":
			hud.show_report("Reloaded %s.luau" % name)
			_reload_stances(name)
		else:
			hud.show_report("%s.luau not reloaded: %s" % [name, err])
			push_warning("Unit script %s: %s" % [name, err])
		unit_scripts[name] = now[name]
	if added:  # a new role script: hand those ships over to it
		for i in ship_classes.size():
			var role: String = classes[ship_classes[i]].role
			if unit_scripts.has(role):
				sim.set_ship_script(i, role)


func _take_script_messages() -> void:
	for m in sim.get_script_messages():
		var who := "%s %d" % [classes[ship_classes[m.ship]].name, m.ship]
		if m.error:
			push_warning("[%s] %s" % [who, m.text])
			var now := Time.get_ticks_msec() / 1000.0
			if now - last_script_error > 2.0:
				last_script_error = now
				hud.show_report("Script error on %s: %s" % [who, m.text])
		else:
			print("[%s] %s" % [who, m.text])
			if selected.has(m.ship):
				hud.show_report("%s: %s" % [who, m.text])


func _read_tracks() -> void:
	seen.clear()
	var t: PackedFloat32Array = sim.get_tracks(0, world_origin)
	for k in t.size() / 8:
		var o := k * 8
		# [position (the track's, off by up to the error), fresh, bands (+64: class known), error m]
		seen[int(t[o])] = [Vector3(t[o + 1], t[o + 2], t[o + 3]), t[o + 5] > 0.5, int(t[o + 6]), t[o + 7]]
		# A contact ping when an enemy is seen that we have not seen in the last 20 s.
		var ship := int(t[o])
		if t[o + 5] > 0.5 and pings != null:
			var now := sim.get_time()
			if now - _last_fresh.get(ship, -1000.0) > 20.0 and ship_flags.size() > ship and ship_flags[ship] < 3:
				var role: String = classes[ship_classes[ship]].role
				if not classified(ship):
					role = "unknown (%s)" % Hud.band_names(int(t[o + 6]) & 63)
				pings.ping(seen[ship][0], "contact", ("heat: %s" if int(t[o + 6]) == 2 else "contact: %s") % role)
			_last_fresh[ship] = now


func _take_events() -> void:
	var e: PackedFloat32Array = sim.get_events(world_origin)
	for k in e.size() / 6:
		var o := k * 6
		var type := int(e[o])
		var pos := Vector3(e[o + 1], e[o + 2], e[o + 3])
		var size := e[o + 4]
		match type:
			0:
				_add_flash(pos, size * 0.6, 0.25, Color(0.7, 0.8, 1.0))
				pings.note_hit(pos, int(e[o + 5]), size * size)
			1:
				_add_flash(pos, size, 0.4, Color(1.0, 0.7, 0.3))
				pings.note_hit(pos, int(e[o + 5]), size * size)
			2:
				_add_flash(pos, size * 0.8, 1.6, Color(1.0, 0.85, 0.5))
				_add_flash(pos, size * 0.4, 0.6, Color(1.0, 1.0, 0.9))
				var who := int(e[o + 5])
				if selected.has(who):
					hud.show_report("%s %d destroyed" % [classes[ship_classes[who]].name, who])
				if ship_sides[who] == 0:
					panel.log_event("Lost %s %d" % [classes[ship_classes[who]].name, who], CommandPanel.COL_BAD)
					pings.ping(pos, "lost", "lost %s %d" % [classes[ship_classes[who]].name, who])
				elif god_view or seen.has(who):
					panel.log_event("Destroyed enemy %s %d" % [classes[ship_classes[who]].name, who], CommandPanel.COL_GOOD)
					pings.ping(pos, "kill", "killed %s" % classes[ship_classes[who]].role)
			6:  # a hull (or a derelict) falls apart into debris
				_add_flash(pos, size * 0.6, 1.0, Color(1.0, 0.75, 0.45))
			7:  # a derelict recrewed: a working ship again, maybe on our side now
				var rv := int(e[o + 5])
				_add_flash(pos, size * 0.5, 1.0, Color(0.5, 1.0, 0.6))
				ship_sides = sim.get_ship_sides()  # a captured ship changes sides
				panel.log_event("%s %d is back in service" % [classes[ship_classes[rv]].name, rv], CommandPanel.COL_GOOD)
				pings.ping(pos, "info", "%s %d back in service" % [classes[ship_classes[rv]].name, rv])
			19:  # a yard finished a ship; it joined the battle this tick
				var nb := int(e[o + 5])
				if ship_sides[nb] == 0:
					_add_flash(pos, size * 0.5, 0.8, Color(0.5, 0.9, 1.0))
					panel.log_event("%s %d built" % [classes[ship_classes[nb]].name, nb], CommandPanel.COL_GOOD)
					pings.ping(pos, "info", "%s %d built" % [classes[ship_classes[nb]].name, nb])
			8:  # a derelict taken apart at a yard
				panel.log_event("%s %d recycled" % [classes[ship_classes[int(e[o + 5])]].name, int(e[o + 5])], CommandPanel.COL_GOOD)
			11:  # a shield stopped a shot
				_add_flash(pos, size, 0.3, Color(0.4, 0.7, 1.0))
				pings.note_hit(pos, int(e[o + 5]), size * size * 0.3)
			12:  # laser beam end point (beams are drawn in step 4)
				_add_flash(pos, size, 0.15, Color(1.0, 0.4, 0.4))
				pings.note_hit(pos, int(e[o + 5]), size * size * 4.0)
			13:  # plasma burst; size is the splash radius
				_add_flash(pos, size * 0.5, 0.6, Color(0.6, 1.0, 0.5))
			14:  # missile launch
				_add_flash(pos, size, 0.2, Color(1.0, 0.9, 0.6))
			15:  # conventional warhead
				_add_flash(pos, size, 0.6, Color(1.0, 0.6, 0.2))
			16:  # nuclear warhead
				_add_flash(pos, size, 3.0, Color(1.0, 1.0, 0.95))
			17:  # a missile shot down
				_add_flash(pos, size, 0.2, Color(0.9, 0.9, 0.5))
			18:  # EM pulse
				_add_flash(pos, size * 0.3, 0.3, Color(0.6, 0.6, 1.0))
			3:  # collision
				_add_flash(pos, size, 0.8, Color(1.0, 0.55, 0.25))
			4:  # a new mothership takes command
				if ship_sides[int(e[o + 5])] == 0:
					pings.ping(pos, "uplink", "%s %d taking command" % [classes[ship_classes[int(e[o + 5])]].name, int(e[o + 5])])
					panel.log_event("Mothership lost; %s %d taking command" % [classes[ship_classes[int(e[o + 5])]].name, int(e[o + 5])], CommandPanel.COL_WARN)
				hud.show_report("%s %d is taking command (uplink down for %d s)" % [classes[ship_classes[int(e[o + 5])]].name, int(e[o + 5]), 10] if ship_sides[int(e[o + 5])] == 0 else "The enemy mothership was lost; another ship is taking command")
			5:  # a side has no mothership left
				hud.show_report("DEFEAT: no ship left to command the fleet" if int(e[o + 5]) == 0 else "VICTORY: the enemy fleet has lost command")
			9:  # a subspace relay taken
				var side: int = sim.get_relays()[int(e[o + 5])].side
				panel.log_event("Relay %d taken by %s" % [int(e[o + 5]), "us: no order delay around it" if side == 0 else "the enemy"],
						CommandPanel.COL_GOOD if side == 0 else CommandPanel.COL_WARN)
			10:  # a subspace relay lost or contested
				panel.log_event("Relay %d lost or contested" % int(e[o + 5]), CommandPanel.COL_WARN)
	if e.size() > 0 and sim.get_tick() % DEBRIS_REFRESH_TICKS != 0:
		_refresh_debris()  # show new wreckage right away


func _add_flash(pos: Vector3, size: float, life: float, color: Color) -> void:
	if flashes.size() >= FLASH_MAX:
		flashes.pop_front()
	flashes.append([pos, maxf(size, 2.0), 0.0, life, color])


func _draw_flashes(delta: float) -> void:
	var mm := flash_mm.multimesh
	var alive := []
	for f in flashes:
		f[2] += delta * (0.0 if paused else time_scale)
		if f[2] < f[3]:
			alive.append(f)
	flashes = alive
	for k in flashes.size():
		var f: Array = flashes[k]
		var t: float = f[2] / f[3]
		var r: float = f[1] * (0.4 + 0.6 * sqrt(t))
		mm.set_instance_transform(k, Transform3D(Basis().scaled(Vector3(r, r, r)), f[0]))
		var c: Color = f[4]
		mm.set_instance_color(k, Color(c.r, c.g, c.b, 1.0 - t))
	mm.visible_instance_count = flashes.size()


func _draw_tracers(alpha: float) -> void:
	var p: PackedFloat32Array = sim.get_projectiles(world_origin)
	var n := mini(p.size() / 7, TRACER_MAX)
	var mm := tracer_mm.multimesh
	var cam_pos := rig.camera.global_position
	for k in n:
		var o := k * 7
		var v := Vector3(p[o + 3], p[o + 4], p[o + 5])
		var pos := Vector3(p[o], p[o + 1], p[o + 2]) + v * tick_seconds * alpha
		var speed := v.length()
		var fwd := v / maxf(speed, 1.0)
		# Width grows with distance so rounds stay visible when zoomed out.
		var width := clampf(pos.distance_to(cam_pos) * 0.002, 0.6, 12.0)
		var side := fwd.cross(Vector3.UP).normalized()
		if side.length_squared() < 0.5:
			side = Vector3.RIGHT
		var up := side.cross(fwd)
		var length := speed * 0.06
		mm.set_instance_transform(k, Transform3D(Basis(side * width, up * width, fwd * length), pos - fwd * length * 0.5))
		mm.set_instance_color(k, SIDE_COLORS[int(p[o + 6])].lightened(0.5))
	# Missiles share the multimesh: fatter, orange, nuclear ones white and bigger.
	var ms: PackedFloat32Array = sim.get_missiles(world_origin)
	var nm := mini(ms.size() / 9, TRACER_MAX - n)
	for k in nm:
		var o := k * 9
		var v := Vector3(ms[o + 3], ms[o + 4], ms[o + 5])
		var pos := Vector3(ms[o], ms[o + 1], ms[o + 2]) + v * tick_seconds * alpha
		var fwd := v.normalized() if v.length_squared() > 1.0 else Vector3.FORWARD
		var nuclear := ms[o + 7] > 0.5
		var width := clampf(pos.distance_to(cam_pos) * (0.006 if nuclear else 0.004), 2.0, 40.0)
		var side := fwd.cross(Vector3.UP).normalized()
		if side.length_squared() < 0.5:
			side = Vector3.RIGHT
		var up := side.cross(fwd)
		mm.set_instance_transform(n + k, Transform3D(Basis(side * width, up * width, fwd * width * 4.0), pos))
		mm.set_instance_color(n + k, Color(1, 1, 0.95) if nuclear else Color(1.0, 0.55, 0.15))
	mm.visible_instance_count = n + nm
	_draw_beams()


# Laser beams: a line from muzzle to where it ended, for a moment.
var beams: Array = []  # [from, to, hit, life]
var beam_mesh: MeshInstance3D

func _draw_beams() -> void:
	var b: PackedFloat32Array = sim.get_beams(world_origin)
	for k in b.size() / 7:
		var o := k * 7
		beams.append([Vector3(b[o], b[o + 1], b[o + 2]), Vector3(b[o + 3], b[o + 4], b[o + 5]), b[o + 6] > 0.5, 0.15])
	if beam_mesh == null:
		beam_mesh = MeshInstance3D.new()
		beam_mesh.mesh = ImmediateMesh.new()
		var mat := StandardMaterial3D.new()
		mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
		mat.vertex_color_use_as_albedo = true
		beam_mesh.material_override = mat
		beam_mesh.custom_aabb = BIG_AABB
		add_child(beam_mesh)
	var im: ImmediateMesh = beam_mesh.mesh
	im.clear_surfaces()
	var keep: Array = []
	for bm in beams:
		bm[3] -= get_process_delta_time()
		if bm[3] > 0.0:
			keep.append(bm)
	beams = keep
	if beams.is_empty():
		return
	im.surface_begin(Mesh.PRIMITIVE_LINES)
	for bm in beams:
		im.surface_set_color(Color(1.0, 0.3, 0.3) if bm[2] else Color(1.0, 0.6, 0.6, 0.5))
		im.surface_add_vertex(bm[0])
		im.surface_add_vertex(bm[1])
	im.surface_end()


# --- orders and selection ----------------------------------------------------------------

## Whether we know what ship `i` is: ours, god view, or an enemy track seen by eye, radar or lidar.
## A heat, EM or grav contact is only a blip of unknown class (docs/sensors.md).
func classified(i: int) -> bool:
	return god_view or ship_sides[i] == 0 or (seen.has(i) and (seen[i][2] & 64) != 0)


## Where ship `i` is drawn and picked: an enemy we can't classify is shown at its track position
## (off by the track's error), since we don't know where it really is.
func shown_position(i: int) -> Vector3:
	if not classified(i) and seen.has(i):
		return seen[i][0]
	return _ship_position(curr_xf, i)


func _screen_pos(i: int) -> Variant:
	var p := shown_position(i)
	if rig.camera.is_position_behind(p):
		return null
	return rig.camera.unproject_position(p)


# Side 0's uplink chain: a faint line from each linked ship to the ship it relays through.
func _draw_uplinks(alpha: float) -> void:
	if uplink_lines == null:
		uplink_lines = MeshInstance3D.new()
		uplink_lines.mesh = ImmediateMesh.new()
		var mat := StandardMaterial3D.new()
		mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
		mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
		mat.vertex_color_use_as_albedo = true
		mat.no_depth_test = true
		uplink_lines.material_override = mat
		add_child(uplink_lines)
	var im := uplink_lines.mesh as ImmediateMesh
	im.clear_surfaces()
	if not show_uplinks:
		return
	var links: PackedInt32Array = sim.get_uplinks()
	var any := false
	for i in links.size():
		if ship_sides[i] != 0 or links[i] < 0 or ship_flags[i] >= 3:
			continue
		if not any:
			im.surface_begin(Mesh.PRIMITIVE_LINES)
			any = true
		var a := _ship_position(prev_xf, i).lerp(_ship_position(curr_xf, i), alpha)
		var b := _ship_position(prev_xf, links[i]).lerp(_ship_position(curr_xf, links[i]), alpha)
		var c := Color(0.45, 0.85, 1.0, 0.35 if selected.has(i) else 0.12)
		im.surface_set_color(c)
		im.surface_add_vertex(a)
		im.surface_set_color(c)
		im.surface_add_vertex(b)
	if any:
		im.surface_end()


# The visible enemy nearest the cursor (within 40 px), or -1.
func _enemy_near(mouse: Vector2) -> int:
	var best := -1
	var best_d := 40.0
	for i in ship_sides.size():
		if ship_sides[i] == 0 or ship_flags[i] >= 3:
			continue
		if not god_view and not (seen.has(i) and seen[i][1]):
			continue
		var sp: Variant = _screen_pos(i)
		if sp != null and (sp as Vector2).distance_to(mouse) < best_d:
			best_d = (sp as Vector2).distance_to(mouse)
			best = i
	return best


# Ram: the selection flies into the visible enemy nearest the cursor.
func _order_ram(mouse: Vector2) -> void:
	var best := _enemy_near(mouse)
	if best < 0 or selected.is_empty():
		return
	for i in selected:
		sim.order_ram(i, best)
		move_widget.forget(i)
	hud.flash_order(_ship_position(curr_xf, best), "ram")
	panel.log_event("%d ships ramming %s %d" % [selected.size(), classes[ship_classes[best]].name, best], CommandPanel.COL_WARN)


# Attack: the selection closes on the visible enemy nearest the cursor and keeps its guns on it.
func _order_attack(mouse: Vector2) -> void:
	var best := _enemy_near(mouse)
	if best < 0 or selected.is_empty():
		return
	for i in selected:
		sim.order_attack(i, best)
		move_widget.forget(i)
	hud.flash_order(_ship_position(curr_xf, best), "attack")
	panel.log_event("%d ships attacking %s %d" % [selected.size(), classes[ship_classes[best]].name, best])


# --- economy (docs/economy.md) ----------------------------------------------------------------

# Our ship nearest the cursor (within 40 px), or -1.
func _friend_near(mouse: Vector2) -> int:
	var best := -1
	var best_d := 40.0
	for i in ship_sides.size():
		if ship_sides[i] != 0 or ship_flags[i] == 3:
			continue
		var sp: Variant = _screen_pos(i)
		if sp != null and (sp as Vector2).distance_to(mouse) < best_d:
			best_d = (sp as Vector2).distance_to(mouse)
			best = i
	return best


func _can_gather(i: int) -> bool:
	for m in classes[ship_classes[i]].modules:
		if m.type == "scoop" or m.type == "miner":
			return true
	return false


# Harvest: every ship in the selection with a scoop or a mining rig gathers from the nearest
# source and keeps going round (want: -1 anything, 0 gas, 1 metal).
func _order_harvest(want: int) -> void:
	var n := 0
	for i in selected:
		if _can_gather(i) and sim.get_ship_status(i).linked:
			sim.order_harvest(i, want)
			move_widget.forget(i)
			n += 1
	if n > 0:
		panel.log_event("%d harvesters gathering %s" % [n, ["anything", "gas", "metal"][want + 1]])
	else:
		hud.show_report("Nothing selected can harvest (needs a scoop or a mining rig, and the uplink)")


# Ferry: holds in the selection load at a depot and deliver to the clicked one, round and round.
# They load at the mothership, or, when the mothership is the destination, at the nearest other
# depot.
func _order_ferry(to: int) -> void:
	if to < 0 or sim.get_ship_status(to).depot_capacity <= 0:
		hud.show_report("Ferry: click one of our ships with a depot (the mothership or a flagship)")
		return
	var from: int = sim.get_side_status(0).mothership
	if from == to or from < 0:
		from = -1
		var best := INF
		var p := _ship_position(curr_xf, to)
		for i in ship_sides.size():
			if i == to or ship_sides[i] != 0 or ship_flags[i] == 3 or sim.get_ship_status(i).depot_capacity <= 0:
				continue
			var d := _ship_position(curr_xf, i).distance_to(p)
			if d < best:
				best = d
				from = i
	if from < 0:
		hud.show_report("Ferry: no other depot to load at")
		return
	var n := 0
	for i in selected:
		if i != from and i != to and sim.get_ship_status(i).hold_capacity > 0:
			sim.order_ferry(i, from, to)
			move_widget.forget(i)
			n += 1
	panel.log_event("%d ships ferrying %s %d -> %s %d" % [n, classes[ship_classes[from]].name, from, classes[ship_classes[to]].name, to])


# --- wrecks (docs/wrecks.md) -------------------------------------------------------------------

const WRECK_ORDERS := ["repair", "recrew", "rescue", "refurbish", "recycle"]


# The derelict nearest the cursor (within 40 px), or -1; with friends_too, our damaged ships count.
func _wreck_near(mouse: Vector2, friends_too: bool) -> int:
	var best := -1
	var best_d := 40.0
	for i in ship_sides.size():
		var ok: bool = ship_flags[i] == 3 or (friends_too and ship_sides[i] == 0 and ship_flags[i] < 3)
		if not ok:
			continue
		var sp: Variant = _screen_pos(i)
		if sp != null and (sp as Vector2).distance_to(mouse) < best_d:
			best_d = (sp as Vector2).distance_to(mouse)
			best = i
	return best


func wreck_report(i: int) -> String:
	var st: Dictionary = sim.get_ship_status(i)
	var t := "%s %d" % [classes[ship_classes[i]].name, i]
	if st.derelict:
		t += ": derelict, %d / %d survivors, hull %d%%" % [st.crew, st.crew_max, roundi(100.0 * st.structure / st.structure_max)]
	else:
		t += ": crew %d / %d, hull %d%%" % [st.crew, st.crew_max, roundi(100.0 * st.structure / st.structure_max)]
	return t


# Repair, recrew, rescue, refurbish or recycle `target` with the ships in the selection that can.
# Refurbish and recycle send one tug (the first able ship); the nearest yard does the work.
func _order_wreck(kind: String, target: int) -> void:
	if target < 0:
		hud.show_report("%s: click a derelict (grey)%s" % [kind.capitalize(), " or one of our ships" if kind in ["repair", "recrew"] else ""])
		return
	var n := 0
	for i in selected:
		if i == target:
			continue
		var st: Dictionary = sim.get_ship_status(i)
		if not st.linked:
			continue
		match kind:
			"repair":
				if st.repair_rate > 0:
					sim.order_repair(i, target)
					n += 1
			"recrew":
				if st.berths > 0:
					sim.order_recrew(i, target)
					n += 1
			"rescue":
				if st.berths > 0:
					sim.order_rescue(i, target)
					n += 1
			"refurbish", "recycle":
				if st.repair_rate > 0 and n == 0 and st.depot_capacity <= 0:  # a tug, not a yard
					if kind == "refurbish":
						sim.order_refurbish(i, target, -1)
					else:
						sim.order_recycle(i, target, -1)
					n += 1
		if n > 0 and kind in ["refurbish", "recycle"]:
			move_widget.forget(i)
			break
		move_widget.forget(i)
	if n == 0:
		var need := {"repair": "a repair bay", "recrew": "a crew reserve", "rescue": "a crew reserve",
			"refurbish": "a repair ship to tow it", "recycle": "a repair ship to tow it"}
		hud.show_report("%s: nothing selected has %s (and the uplink)" % [kind.capitalize(), need[kind]])
		return
	hud.flash_order(_ship_position(curr_xf, target), "repair")
	panel.log_event("%s %s (%d ships)" % [kind.capitalize(), wreck_report(target), n])


func _order_unload() -> void:
	for i in selected:
		if sim.get_ship_status(i).hold_capacity > 0:
			sim.order_unload(i, -1)
			move_widget.forget(i)


func _toggle_hold_fire() -> void:
	if selected.is_empty():
		return
	var any_firing := false
	for i in selected:
		if not sim.get_ship_status(i).hold_fire:
			any_firing = true
	for i in selected:
		sim.set_hold_fire(i, any_firing)
	hud.show_report(("%d ships holding fire" if any_firing else "%d ships free to fire") % selected.size())


func _set_pick_mode(mode: String) -> void:
	pick_mode = mode if not selected.is_empty() else ""
	match pick_mode:
		"attack": panel.set_pick_mode("ATTACK: click an enemy ship (Esc or right click cancels)")
		"ram": panel.set_pick_mode("RAM: click an enemy ship (Esc or right click cancels)")
		"ferry": panel.set_pick_mode("FERRY: click the depot ship to deliver to (Esc or right click cancels)")
		"repair": panel.set_pick_mode("REPAIR: click a derelict or one of our damaged ships (Esc or right click cancels)")
		"recrew": panel.set_pick_mode("RECREW: click a derelict to crew from the reserve (Esc or right click cancels)")
		"rescue": panel.set_pick_mode("RESCUE: click a derelict to take its survivors off (Esc or right click cancels)")
		"refurbish": panel.set_pick_mode("REFURBISH: click a derelict to tow to the nearest yard (Esc or right click cancels)")
		"recycle": panel.set_pick_mode("RECYCLE: click a derelict to tow to the nearest yard for metal (Esc or right click cancels)")
		_: panel.set_pick_mode("")


# Ctrl+digit stores the selection as a group; the digit selects it (twice: and focuses it).
func _control_group(n: int, assign: bool) -> void:
	if assign:
		groups[n] = selected.keys()
		hud.show_report("Group %d: %d ships" % [n, selected.size()])
		return
	var members: Array = groups.get(n, [])
	var again := not selected.is_empty() and selected.size() == members.size()
	for i in members:
		again = again and selected.has(i)
	selected.clear()
	var on_screen := false
	for i in members:
		if i >= ship_flags.size() or ship_flags[i] < 3:
			selected[i] = true
			on_screen = on_screen or _on_screen(i)
	if selected.is_empty():
		hud.show_report("Group %d is empty (Ctrl+%d stores the selection)" % [n, n] if members.is_empty() else "Group %d: no ships left" % n)
		return
	# A group entirely off screen looked like a dead key: take the camera to it straight away.
	if again or not on_screen:
		_focus_selection()
	hud.show_report("Group %d: %d ships%s" % [n, selected.size(), "" if again or not on_screen else "  (%d again to centre)" % n])


func _select_class(cls: int, additive: bool) -> void:
	if not additive:
		selected.clear()
	for i in ship_classes.size():
		if ship_sides[i] == 0 and ship_classes[i] == cls and ship_flags[i] < 3:
			selected[i] = true


func _on_command(name: String) -> void:
	match name:
		"move":
			if not selected.is_empty():
				_order_move(get_viewport().get_mouse_position())
		"attack", "ram", "ferry", "repair", "recrew", "refurbish": _set_pick_mode(name)
		"harvest": _order_harvest(-1)
		"unload": _order_unload()
		"stop": _stop_selection()
		"hold": _toggle_hold_fire()
		"stance": _cycle_stance()
		"cold":
			for i in selected:
				sim.set_run_cold(i, not sim.get_ship_status(i).cold)
		"hide":
			for i in selected:
				sim.order_hide(i)
		"emcon": cycle_emcon(Input.is_key_pressed(KEY_SHIFT))
		"jam": toggle_jamming()
		"scripts": editor.toggle()


## Load (or reload) a unit script from the editor; returns "" or the compile error.
func apply_script(name: String, path: String, text: String) -> String:
	unit_scripts[name] = {"path": path, "text": text, "mtime": FileAccess.get_modified_time(path)}
	var err: String = sim.load_script(name, text)
	if err == "":
		_reload_stances(name)
	return err


func _on_selection_rect(rect: Rect2, additive: bool) -> void:
	if not additive:
		selected.clear()
	if rect.size.length() < 6.0:
		# click: nearest friendly ship marker within 16 px
		var best := -1
		var best_d := 16.0
		for i in ship_sides.size():
			if ship_sides[i] != 0:
				continue
			var s = _screen_pos(i)
			if s != null and (s as Vector2).distance_to(rect.position) < best_d:
				best_d = (s as Vector2).distance_to(rect.position)
				best = i
		if best >= 0:
			selected[best] = true
		return
	var boxed := []
	for i in ship_sides.size():
		if ship_sides[i] != 0 or ship_flags[i] >= 3:
			continue
		var s = _screen_pos(i)
		if s != null and rect.abs().has_point(s):
			boxed.append(i)
	# A box over warships and support ships takes the warships only (Homeworld 3 does this):
	# sweeping the fleet shouldn't pick up the harvesters and the mothership. Alt+drag is the orbit,
	# so to box support ships too, click them with Shift or use the fleet list.
	var military := boxed.filter(func(i): return is_military(i))
	for i in (military if not military.is_empty() else boxed):
		selected[i] = true


func _selection_centroid() -> Vector3:
	var c := Vector3.ZERO
	for i in selected:
		c += _ship_position(curr_xf, i)
	return c / maxf(1.0, selected.size())


func _order_move(screen: Vector2) -> void:
	# Opens the 3D move widget (move_widget.gd); it issues the orders when confirmed.
	move_widget.begin(screen)


func _test_shot(screen: Vector2, shot: Array) -> void:
	# Debug weapon: a ray from the camera through the cursor. Real weapons come in M1 step 3.
	var from := rig.camera.project_ray_origin(screen)
	var dir := rig.camera.project_ray_normal(screen)
	var r: Dictionary = sim.fire(from, dir, shot[0], shot[1], world_origin)
	if r.ship < 0:
		hud.show_report("Test shot: miss")
		return
	var text := "Test shot (%d dmg, %d mm) hit %s %d on the %s: " % [shot[0], shot[1], classes[ship_classes[r.ship]].name, r.ship, r.face]
	if not r.penetrated:
		text += "bounced off the armour"
	elif r.modules.is_empty():
		text += "penetrated, no module reached"
	else:
		var parts := []
		for m in r.modules:
			parts.append("%s -%d (%s)" % [m.name, m.damage, ["ok", "degraded", "destroyed", "unpowered"][m.state]])
		text += ", ".join(parts)
	if r.destroyed:
		text += ". SHIP DESTROYED"
	hud.show_report(text)
	hud.flash_order(from + dir * r.distance, "test")


func _update_ship_panel() -> void:
	if selected.size() != 1:
		hud.show_ship({})
		return
	var i: int = selected.keys()[0]
	var info: Dictionary = sim.get_ship_status(i)
	info["index"] = i
	info["design"] = classes[ship_classes[i]]
	hud.show_ship(info)


func _stop_selection() -> void:
	for i in selected:
		sim.order_stop(i)
		move_widget.forget(i)


func _focus_selection() -> void:
	if not selected.is_empty():
		rig.focus_on(_selection_centroid(), rig.distance)


# --- scale: floating origin, zoom levels, map boundary ------------------------------------

## Map position (sim, doubles) of a view position, clamped inside the map sphere, back in view space.
func clamp_to_map(view_pos: Vector3) -> Vector3:
	var w := Vector3(view_pos.x + world_origin.x, view_pos.y + world_origin.y, view_pos.z + world_origin.z)
	var r := w.length()
	if r > MAP_RADIUS * 0.995:
		w *= MAP_RADIUS * 0.995 / r
	return w - world_origin


# Start looking at side 0's fleet.
func _focus_home() -> void:
	var c := Vector3.ZERO
	var k := 0
	for i in ship_sides.size():
		if ship_sides[i] == 0:
			c += _ship_position(curr_xf, i)
			k += 1
	rig.focus_on(c / maxf(k, 1), 14000.0)


func _rebase_if_needed() -> void:
	var f := rig.focus
	if f.length() < REBASE_DISTANCE:
		return
	var shift := (f / REBASE_GRID).round() * REBASE_GRID
	world_origin += shift
	rig.shift_origin(-shift)
	move_widget.shift_origin(-shift)
	for fl in flashes:
		fl[0] -= shift
	curr_xf = sim.get_ship_transforms(world_origin)
	prev_xf = curr_xf
	boundary.position = -world_origin
	_read_tracks()
	_refresh_debris()


# Strategic zoom: past STRATEGIC_DISTANCE ships are icons only, and debris and rounds are hidden.
func _apply_zoom_level() -> void:
	var strategic := rig.distance > STRATEGIC_DISTANCE
	for cm in class_meshes:
		cm.visible = not strategic
	debris_mm.visible = not strategic
	wreck_mm.visible = not strategic
	tracer_mm.visible = not strategic
	boundary.visible = rig.distance > 150000.0
	var cam := rig.camera
	stars.global_transform = Transform3D(Basis().scaled(Vector3.ONE * cam.far * 0.9), cam.global_position)


func _build_boundary() -> void:
	# Faint wireframe of the map sphere: 12 meridians and 11 parallels.
	var im := ImmediateMesh.new()
	im.surface_begin(Mesh.PRIMITIVE_LINES)
	var segs := 96
	for m in 12:
		var a := TAU * m / 12.0
		for k in segs:
			for e in [k, k + 1]:
				var t: float = PI * e / segs
				im.surface_add_vertex(Vector3(sin(t) * cos(a), cos(t), sin(t) * sin(a)) * MAP_RADIUS)
	for p in range(1, 12):
		var t := PI * p / 12.0
		for k in segs:
			for e in [k, k + 1]:
				var a: float = TAU * e / segs
				im.surface_add_vertex(Vector3(sin(t) * cos(a), cos(t), sin(t) * sin(a)) * MAP_RADIUS)
	im.surface_end()
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	mat.albedo_color = Color(0.4, 0.6, 0.9, 0.12)
	boundary = MeshInstance3D.new()
	boundary.mesh = im
	boundary.material_override = mat
	boundary.custom_aabb = BIG_AABB
	boundary.visible = false
	add_child(boundary)


# --- scene construction ------------------------------------------------------------------

func _build_environment() -> void:
	var env := Environment.new()
	env.background_mode = Environment.BG_COLOR
	env.background_color = Color("05070d")
	env.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	env.ambient_light_color = Color("3a4458")
	env.ambient_light_energy = 0.6
	env.tonemap_mode = Environment.TONE_MAPPER_FILMIC
	var we := WorldEnvironment.new()
	we.environment = env
	add_child(we)
	var sun := DirectionalLight3D.new()
	sun.light_color = Color("fff4e0")
	sun.light_energy = 1.6
	sun.rotation_degrees = Vector3(-35, 40, 0)
	add_child(sun)
	# Star sphere, seeded so the sky is the same every run.
	var rng := RandomNumberGenerator.new()
	rng.seed = 7
	var pts := PackedVector3Array()
	for i in 4000:
		var u := rng.randf_range(-1.0, 1.0)
		var t := rng.randf_range(0.0, TAU)
		var s := sqrt(1.0 - u * u)
		pts.append(Vector3(s * cos(t), u, s * sin(t)))
	var arrays := []
	arrays.resize(Mesh.ARRAY_MAX)
	arrays[Mesh.ARRAY_VERTEX] = pts
	var mesh := ArrayMesh.new()
	mesh.add_surface_from_arrays(Mesh.PRIMITIVE_POINTS, arrays)
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.albedo_color = Color("8d97ab")
	mat.use_point_size = true
	mat.point_size = 1.5
	stars = MeshInstance3D.new()  # unit sphere, kept around the camera just inside the far plane
	stars.mesh = mesh
	stars.material_override = mat
	stars.custom_aabb = AABB(Vector3(-2, -2, -2), Vector3(4, 4, 4))
	stars.extra_cull_margin = 16384.0
	add_child(stars)


func _hull_mesh(boxes: PackedFloat32Array) -> ArrayMesh:
	# The hull's collision boxes from the design file (6 floats each: half extents, centre).
	var st := SurfaceTool.new()
	for b in boxes.size() / 6:
		var box := BoxMesh.new()
		box.size = Vector3(boxes[b * 6], boxes[b * 6 + 1], boxes[b * 6 + 2]) * 2.0
		st.append_from(box, 0, Transform3D(Basis(), Vector3(boxes[b * 6 + 3], boxes[b * 6 + 4], boxes[b * 6 + 5])))
	return st.commit()


func _build_ship_meshes() -> void:
	var counts := []
	counts.resize(classes.size())
	counts.fill(0)
	ship_slot.resize(ship_classes.size())
	for i in ship_classes.size():
		ship_slot[i] = counts[ship_classes[i]]
		counts[ship_classes[i]] += 1
	for c in classes.size():
		var mm := MultiMesh.new()
		mm.transform_format = MultiMesh.TRANSFORM_3D
		mm.use_colors = true
		mm.mesh = _hull_mesh(classes[c].hull_boxes)
		mm.instance_count = counts[c]
		var mat := StandardMaterial3D.new()
		mat.vertex_color_use_as_albedo = true
		mat.metallic = 0.35
		mat.roughness = 0.55
		var mmi := MultiMeshInstance3D.new()
		mmi.multimesh = mm
		mmi.material_override = mat
		add_child(mmi)
		class_meshes.append(mmi)
	for i in ship_classes.size():
		class_meshes[ship_classes[i]].multimesh.set_instance_color(ship_slot[i], SIDE_COLORS[ship_sides[i]] * 0.85)


## Yards add ships during the battle (build_panel.gd): give each new ship a slot in its class's
## multimesh and a marker. Resizing a multimesh clears it, so colours are set again for the class.
func _grow_ships() -> void:
	var old := ship_classes.size()
	ship_classes = sim.get_ship_classes()
	ship_sides = sim.get_ship_sides()
	ship_flags = sim.get_ship_flags()
	prev_xf = curr_xf
	var n := ship_classes.size()
	if n <= old:
		return
	var counts := []
	counts.resize(classes.size())
	counts.fill(0)
	for i in old:
		counts[ship_classes[i]] += 1
	ship_slot.resize(n)
	var grown := {}
	for i in range(old, n):
		ship_slot[i] = counts[ship_classes[i]]
		counts[ship_classes[i]] += 1
		grown[ship_classes[i]] = true
	for c in grown:
		class_meshes[c].multimesh.instance_count = counts[c]
	for i in n:
		if grown.has(ship_classes[i]):
			class_meshes[ship_classes[i]].multimesh.set_instance_color(ship_slot[i], SIDE_COLORS[ship_sides[i]] * 0.85)
	markers.multimesh.instance_count = n


func _build_markers() -> void:
	# Screen-size dots so 12 m fighters stay visible from 10 km away.
	var quad := QuadMesh.new()
	quad.size = Vector2(0.012, 0.012)
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.billboard_mode = BaseMaterial3D.BILLBOARD_ENABLED
	mat.fixed_size = true
	mat.vertex_color_use_as_albedo = true
	mat.no_depth_test = true
	var mm := MultiMesh.new()
	mm.transform_format = MultiMesh.TRANSFORM_3D
	mm.use_colors = true
	mm.mesh = quad
	mm.instance_count = ship_classes.size()
	markers = MultiMeshInstance3D.new()
	markers.multimesh = mm
	markers.material_override = mat
	markers.custom_aabb = BIG_AABB
	add_child(markers)


func _build_module_overlay() -> void:
	# Module boxes drawn through the hull, coloured by state, for the selected ship.
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	mat.vertex_color_use_as_albedo = true
	mat.albedo_color = Color(1, 1, 1, 0.7)
	mat.no_depth_test = true
	var mm := MultiMesh.new()
	mm.transform_format = MultiMesh.TRANSFORM_3D
	mm.use_colors = true
	mm.mesh = BoxMesh.new()
	mm.instance_count = 64
	mm.visible_instance_count = 0
	module_mm = MultiMeshInstance3D.new()
	module_mm.multimesh = mm
	module_mm.material_override = mat
	module_mm.custom_aabb = BIG_AABB
	add_child(module_mm)


func _build_effects() -> void:
	var tmat := StandardMaterial3D.new()
	tmat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	tmat.vertex_color_use_as_albedo = true
	var tmm := MultiMesh.new()
	tmm.transform_format = MultiMesh.TRANSFORM_3D
	tmm.use_colors = true
	tmm.mesh = BoxMesh.new()
	tmm.instance_count = TRACER_MAX
	tmm.visible_instance_count = 0
	tracer_mm = MultiMeshInstance3D.new()
	tracer_mm.multimesh = tmm
	tracer_mm.material_override = tmat
	tracer_mm.custom_aabb = BIG_AABB
	add_child(tracer_mm)

	var fmat := StandardMaterial3D.new()
	fmat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	fmat.vertex_color_use_as_albedo = true
	fmat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	fmat.blend_mode = BaseMaterial3D.BLEND_MODE_ADD
	var sphere := SphereMesh.new()
	sphere.radial_segments = 12
	sphere.rings = 6
	var fmm := MultiMesh.new()
	fmm.transform_format = MultiMesh.TRANSFORM_3D
	fmm.use_colors = true
	fmm.mesh = sphere
	fmm.instance_count = FLASH_MAX
	fmm.visible_instance_count = 0
	flash_mm = MultiMeshInstance3D.new()
	flash_mm.multimesh = fmm
	flash_mm.material_override = fmat
	flash_mm.custom_aabb = BIG_AABB
	add_child(flash_mm)

	var wmat := StandardMaterial3D.new()
	wmat.albedo_color = Color("4a4f58")
	wmat.metallic = 0.5
	wmat.roughness = 0.6
	var wmm := MultiMesh.new()
	wmm.transform_format = MultiMesh.TRANSFORM_3D
	var cube := BoxMesh.new()
	cube.size = Vector3(2, 2, 2)  # scaled by half extents
	wmm.mesh = cube
	wmm.instance_count = 8000
	wmm.visible_instance_count = 0
	wreck_mm = MultiMeshInstance3D.new()
	wreck_mm.multimesh = wmm
	wreck_mm.material_override = wmat
	wreck_mm.custom_aabb = BIG_AABB
	add_child(wreck_mm)


func _build_debris() -> void:
	var rock := SphereMesh.new()
	rock.radius = 1.0
	rock.height = 2.0
	rock.radial_segments = 6
	rock.rings = 3
	var mat := StandardMaterial3D.new()
	mat.albedo_color = Color("9c8f80")
	mat.roughness = 0.9
	var mm := MultiMesh.new()
	mm.transform_format = MultiMesh.TRANSFORM_3D
	mm.mesh = rock
	mm.instance_count = DEBRIS_MAX
	mm.visible_instance_count = 0
	debris_mm = MultiMeshInstance3D.new()
	debris_mm.multimesh = mm
	debris_mm.material_override = mat
	debris_mm.custom_aabb = BIG_AABB
	add_child(debris_mm)
	_refresh_debris()


# --- usability helpers (after Homeworld 2 and 3; docs/rts.md) ------------------------------------

const SUPPORT_ROLES := ["harvester", "transport", "tender", "drone"]
const DAMAGED_BELOW := 0.75            # hull fraction under which X keeps a ship
const STANCES := ["neutral", "aggressive", "evasive"]


## A warship: not the mothership and not a support hull (harvesters, transports, tenders, drones).
func is_military(i: int) -> bool:
	if SUPPORT_ROLES.has(classes[ship_classes[i]].role):
		return false
	return not sim.get_ship_status(i).mothership


func _ours_alive(i: int) -> bool:
	return ship_sides[i] == 0 and ship_flags[i] < 3


## M: every warship of ours (Shift adds to the selection).
func select_military(additive := false) -> void:
	if not additive:
		selected.clear()
	for i in ship_sides.size():
		if _ours_alive(i) and is_military(i):
			selected[i] = true
	hud.show_report("All warships: %d" % selected.size())


## Our gatherers with nothing to do: no task and no order from the player.
func idle_harvesters() -> Array:
	var out := []
	for i in ship_sides.size():
		if not _ours_alive(i) or not _can_gather(i):
			continue
		var st: Dictionary = sim.get_ship_status(i)
		if st.task == 0 and not st.player_order and st.job == 0:
			out.append(i)
	return out


## I: select the idle harvesters (and centre on them when pressed again).
func select_idle_harvesters() -> void:
	var idle := idle_harvesters()
	if idle.is_empty():
		hud.show_report("No idle harvesters")
		return
	var again := selected.size() == idle.size() and idle.all(func(i): return selected.has(i))
	selected.clear()
	for i in idle:
		selected[i] = true
	if again:
		_focus_selection()
	hud.show_report("%d idle harvester%s  (J: harvest)" % [idle.size(), "" if idle.size() == 1 else "s"])


## X: keep only the damaged ships of the selection (hull under 75%, or a module down).
func keep_damaged() -> void:
	var keep := []
	for i in selected:
		var st: Dictionary = sim.get_ship_status(i)
		if st.structure < st.structure_max * DAMAGED_BELOW or ship_flags[i] >= 1:
			keep.append(i)
	if keep.is_empty():
		hud.show_report("Nothing in the selection is damaged")
		return
	selected.clear()
	for i in keep:
		selected[i] = true
	hud.show_report("%d damaged ships" % keep.size())


## Z: every ship of ours of the same class as one in the selection.
func select_same_class() -> void:
	var cls := {}
	for i in selected:
		cls[ship_classes[i]] = true
	if cls.is_empty():
		return
	for i in ship_sides.size():
		if _ours_alive(i) and cls.has(ship_classes[i]):
			selected[i] = true
	hud.show_report("Same class: %d ships" % selected.size())


## Home: select the mothership; pressed again soon after (or already selected), centre on it.
func _select_mothership() -> void:
	var m: int = sim.get_side_status(0).mothership
	if m < 0:
		_focus_home()
		return
	var now := Time.get_ticks_msec() / 1000.0
	var again := (selected.size() == 1 and selected.has(m)) and now - _home_pressed < 1.5
	_home_pressed = now
	selected.clear()
	selected[m] = true
	if again:
		rig.focus_on(_ship_position(curr_xf, m), clampf(rig.distance, 2000.0, 30000.0))


## Period: take the camera to the latest event (contact, loss, battle...); again steps back.
func focus_last_event() -> void:
	var e: Dictionary = pings.next_event()
	if e.is_empty():
		hud.show_report("Nothing has happened yet")
		return
	overlay.follow = false
	rig.focus_on(e.pos, clampf(rig.distance, 3000.0, 40000.0))
	hud.show_report("%s  (%d of %d; . again for older)" % [e.label, e.index + 1, pings.history.size()])


func _on_speed(scale: float) -> void:
	if scale == 0.0:
		paused = not paused
		return
	paused = false
	time_scale = scale


## Shift+P: nearly paused (x0.05) to give orders in a fight, and back to the speed before.
func _toggle_nearly_paused() -> void:
	paused = false
	if time_scale <= 0.05:
		time_scale = _speed_before_slow
	else:
		_speed_before_slow = time_scale
		time_scale = 0.05


# Stances: how a ship behaves when the player is not steering it. Each stance is a copy of the
# ship's script with one line in front, `local STANCE = "aggressive";`, loaded under the name
# "<script>:<stance>". The scripts read STANCE (nil in the plain script: neutral). This keeps the
# stance in the UI and the scripts; the sim only sees which script a ship runs.

## The stance of ship i, from the name of the script it runs.
func stance_of(i: int) -> String:
	var name: String = sim.get_ship_script(i)
	var k := name.find(":")
	return name.substr(k + 1) if k >= 0 else "neutral"


## The selection's EMCON level, or -1 when it is mixed (or nothing is selected).
func selection_emcon() -> int:
	var lv := -1
	for i in selected:
		var e: int = sim.get_ship_status(i).emcon
		if _emcon_sent.has(i) and sim.get_orders_in_flight(i) > 0:
			e = _emcon_sent[i]   # still on its way up the uplink: count what was ordered
		if lv >= 0 and e != lv:
			return -1
		lv = e
	return lv


## Shift+C (or the EMCON button): the selection steps to the next emission control level, 0 to 3
## and round (`back`: the other way). A mixed selection starts from level 1. docs/sensors.md.
func cycle_emcon(back := false) -> void:
	if selected.is_empty():
		return
	var lv := selection_emcon()
	if lv < 0:
		lv = 1
	else:
		lv = (lv + (3 if back else 1)) % 4
	for i in selected:
		sim.set_emcon(i, lv)
		_emcon_sent[i] = lv
	hud.show_report("EMCON %s" % Hud.EMCON_NAMES[lv])


## The Jam button: selected ships with a jammer start (or stop) jamming. Jamming needs EMCON 0,
## so it is set too; stopping puts them back to the default, 1.
func toggle_jamming() -> void:
	var jammers := selected.keys().filter(func(i): return sim.get_ship_status(i).jam_range > 0.0)
	if jammers.is_empty():
		hud.show_report("No jammer in the selection")
		return
	var on: bool = not jammers.any(func(i): return sim.get_ship_status(i).jamming)
	for i in jammers:
		sim.set_emcon(i, 0 if on else 1)
		_emcon_sent[i] = 0 if on else 1
		sim.set_jamming(i, on)
	hud.show_report("%d ships %s" % [jammers.size(), "jamming (EMCON 0: loud on EM)" if on else "stop jamming (EMCON 1)"])


## The selection's stance, or "" when it is mixed.
func selection_stance() -> String:
	var st := ""
	for i in selected:
		var s := stance_of(i)
		if st != "" and s != st:
			return ""
		st = s
	return st if st != "" else "neutral"


func set_stance(stance: String) -> void:
	var n := 0
	for i in selected:
		var base: String = sim.get_ship_script(i).get_slice(":", 0)
		if base == "" or not unit_scripts.has(base):
			continue
		var name := base if stance == "neutral" else "%s:%s" % [base, stance]
		if stance != "neutral" and _load_stance_script(base, stance) != "":
			continue
		if sim.set_ship_script(i, name):
			n += 1
	if n > 0:
		hud.show_report("%d ships %s" % [n, stance])


func _cycle_stance() -> void:
	var st := selection_stance()
	set_stance(STANCES[(STANCES.find(st) + 1) % STANCES.size()] if st != "" else "neutral")


## Load "<base>:<stance>": the base script with the stance line in front (same line, so error
## line numbers still match the file). Returns "" or the compile error.
func _load_stance_script(base: String, stance: String) -> String:
	var err: String = sim.load_script("%s:%s" % [base, stance], 'local STANCE = "%s"; ' % stance + unit_scripts[base].text)
	if err != "":
		push_warning("Stance script %s:%s: %s" % [base, stance, err])
	return err


## Reload every stance copy of `base` after the base script changed.
func _reload_stances(base: String) -> void:
	var done := {}
	for i in ship_sides.size():
		var name: String = sim.get_ship_script(i)
		if name.begins_with(base + ":") and not done.has(name):
			done[name] = true
			_load_stance_script(base, name.get_slice(":", 1))


## True if ship i's marker is inside the viewport.
func _on_screen(i: int) -> bool:
	var sp: Variant = _screen_pos(i)
	return sp != null and get_viewport().get_visible_rect().has_point(sp)
