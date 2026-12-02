## Tactical overlay: makes movement, sensors and the fog of war readable. Greybox lines and labels.
##
## - Motion: a velocity line ahead of every ship you can see and a fading trail behind it.
## - Selected ships: sensor sphere (sees a frigate at this range), inner ring (sees a fighter),
##   gun range, a line to each enemy the ship sees itself (bright) or knows of over the uplink
##   (dim), a red line to what its guns are on, and a status tag (speed, cruise, order or script,
##   uplink).
## Three overlay levels, as in Homeworld's tactical overlay (Tab cycles, V jumps to sensors and back):
## - 0 calm (default): only selected ships get motion lines, a group gets one tag, contacts are a
##   small ring; hover a ship or contact for its tag.
## - 1 tags and motion: every visible ship's motion, every selected ship's tag, contact tags.
## - 2 sensors: also sensor and gun rings, lines to what each ship sees, the coverage outline.
##
## - Sensor coverage (tactical view): one blended outline of what the fleet can see together (the union of
##   every ship's sensor circle, seen from above), so the edge of the fog of war is visible.
## - Fog of war: enemies in contact get a red ring and a tag (class, bands, position error). A
##   contact seen only on heat, EM or grav is an orange blip of unknown class, drawn where the track
##   puts it, with a ring for how far off that may be. Lost tracks show
##   where they were last guessed to be, with a ring that grows as the guess gets older.
## - Camera follow: F focuses and follows the selection (F again stops), double click a ship to
##   select, zoom to and follow it. WASD pans and stops following.
##
## Reads the sim only; never changes it.
class_name TacticalOverlay
extends Node3D

const COL_SENSOR := Color(0.4, 0.85, 1.0, 0.30)
const COL_SENSOR_INNER := Color(0.4, 0.85, 1.0, 0.16)
const COL_COVERAGE := Color(0.4, 0.85, 1.0, 0.35)
const COL_GUNS := Color(1.0, 0.6, 0.25, 0.35)
const COL_SEES := Color(1.0, 0.4, 0.3, 0.75)
const COL_SHARED := Color(1.0, 0.4, 0.3, 0.22)
const COL_AIM := Color(1.0, 0.15, 0.1, 0.9)
const COL_CONTACT := Color(1.0, 0.35, 0.25, 0.85)
const COL_LOST := Color(0.7, 0.6, 0.55, 0.55)
const COL_RELAY_FREE := Color(0.85, 0.85, 0.6, 0.55)
const COL_BLIP := Color(1.0, 0.62, 0.3, 0.85)     # contact of unknown class (heat, EM or grav only)
const TRAIL_STEP := 1.0          # s of sim time between trail points
const TRAIL_POINTS := 40
const LEAD_SECONDS := 20.0       # velocity line: where the ship will be in this long
const DETAIL_MAX := 12           # selected ships that get the full sensor drawing
const FIGHTER_FACTOR := 0.245    # sqrt(15 m / 250 m): visual range on a fighter vs a frigate
const LOST_GROWTH := 150.0       # m per second a lost track's uncertainty ring grows
const STATUS_REFRESH := 0.25     # s between ship status reads
const CALM_LEAD_SECONDS := 10.0  # outside tactical view: shorter lead line, selected ships only
const CALM_TRAIL_POINTS := 15
const HOVER_RADIUS := 24.0       # px: a ship this close to the cursor gets its own tag

var main: Node                   # main.gd
var stage := 0                   # overlay level: 0 calm, 1 tags and motion, 2 sensors (Tab cycles)
var show_tags := true            # Backspace hides the HUD, tags included
var follow := false

var _mesh := ImmediateMesh.new()
var _layer := CanvasLayer.new()
var _labels: Array[Label] = []
var _used_labels := 0
var _placed: Array[Rect2] = []   # screen boxes of the tags drawn this frame
var _trails := {}                # ship -> Array of map positions (Vector3, view + origin)
var _last_trail_time := -100.0
var _status := {}                # ship -> get_ship_status() dictionary, refreshed every STATUS_REFRESH
var _status_age := 100.0
var _gun_range := {}             # class index -> longest gun range, m (from the design files)
var _had_order := {}             # ship -> player_order last frame (to report arrivals)
var _coverage := PackedVector3Array()   # blended sensor coverage outline, line pairs, map coordinates


func _ready() -> void:
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.vertex_color_use_as_albedo = true
	mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	mat.no_depth_test = true
	var mi := MeshInstance3D.new()
	mi.mesh = _mesh
	mi.material_override = mat
	mi.custom_aabb = AABB(Vector3(-3e6, -3e6, -3e6), Vector3(6e6, 6e6, 6e6))
	mi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	add_child(mi)
	add_child(_layer)
	_bars.set_anchors_preset(Control.PRESET_FULL_RECT)
	_bars.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_bars.draw.connect(_draw_bars)
	_layer.add_child(_bars)


func build() -> void:
	_read_gun_ranges()
	main.rig.manual_pan.connect(func() -> void: follow = false)


func _read_gun_ranges() -> void:
	# The sim's class list has no gun ranges, so read them from the design files by hull name.
	var by_name := {}
	var designs: Dictionary = Designs.load_all()
	for id in designs:
		var d = JSON.parse_string(designs[id])
		if d is Dictionary:
			var r := 0.0
			for m in d.get("modules", []):
				if m.get("type", "") == "gun":
					r = maxf(r, float(m.get("range", 0.0)))
			by_name[d.get("name", "")] = r
	for c in main.classes.size():
		_gun_range[c] = by_name.get(main.classes[c].name, 0.0)


# --- input: follow and double click ------------------------------------------------------

func _unhandled_input(event: InputEvent) -> void:
	# Right click on a ship: the order it suggests (attack, repair, move to), or with nothing
	# selected or Alt held, its menu (order_queue.gd). On empty space it falls through to the move disc.
	if event is InputEventMouseButton and event.pressed and event.button_index == MOUSE_BUTTON_RIGHT \
			and not main.move_widget.active and main.pick_mode == "":
		if main.queue.right_click(event.position, event.ctrl_pressed, event.alt_pressed):
			get_viewport().set_input_as_handled()
			return
	if event is InputEventMouseButton and event.double_click and event.button_index == MOUSE_BUTTON_LEFT:
		var ship := _ship_near(event.position)
		if ship < 0:
			return
		if main.ship_sides[ship] == 0:
			main.selected.clear()
			main.selected[ship] = true
		follow_ship(ship)
		get_viewport().set_input_as_handled()


## Focus on the selection and keep following it, or stop following if already doing so.
func toggle_follow() -> void:
	if main.selected.is_empty():
		follow = false
		return
	follow = not follow
	if follow:
		main.rig.set_focus_target(main._selection_centroid())
	main.hud.show_report("Camera following the selection (F again or WASD to stop)" if follow else "Camera free")


var _follow_ship := -1           # a single ship to follow (double click), else the selection


func follow_ship(i: int) -> void:
	_follow_ship = i
	follow = true
	var length: float = main.classes[main.ship_classes[i]].length
	main.rig.focus_on(main._ship_position(main.curr_xf, i), clampf(length * 8.0, 400.0, main.rig.distance))


## Context menu for one ship: centre, zoom to, follow, select, and (enemies) attack or ram it.
func open_ship_menu(ship: int, at: Vector2) -> void:
	if _menu == null:
		_menu = PopupMenu.new()
		_layer.add_child(_menu)
		_menu.id_pressed.connect(_on_menu)
	_menu.clear()
	_menu_ship = ship
	var friendly: bool = main.ship_sides[ship] == 0
	var title := "%s %d (%s)" % [main.classes[main.ship_classes[ship]].name, ship, main.classes[main.ship_classes[ship]].role]
	_menu.add_separator(title if friendly else "Enemy " + title)
	_menu.add_item("Centre camera", MENU_CENTRE)
	_menu.add_item("Zoom to", MENU_ZOOM)
	_menu.add_item("Follow", MENU_FOLLOW)
	if friendly:
		_menu.add_item("Select", MENU_SELECT)
		_menu.add_item("Add to selection", MENU_ADD)
	elif not main.selected.is_empty():
		_menu.add_separator()
		_menu.add_item("Attack with selection (%d)" % main.selected.size(), MENU_ATTACK)
		_menu.add_item("Ram with selection (%d)" % main.selected.size(), MENU_RAM)
	_menu.reset_size()
	_menu.popup(Rect2i(Vector2i(at), Vector2i.ZERO))


const MENU_CENTRE := 1
const MENU_ZOOM := 2
const MENU_FOLLOW := 3
const MENU_SELECT := 4
const MENU_ADD := 5
const MENU_ATTACK := 6
const MENU_RAM := 7
var _menu: PopupMenu
var _menu_ship := -1


func _on_menu(id: int) -> void:
	var i := _menu_ship
	if i < 0 or i >= main.ship_sides.size() or (main.ship_flags.size() > i and main.ship_flags[i] == 3):
		return
	var p: Vector3 = main._ship_position(main.curr_xf, i)
	var length: float = main.classes[main.ship_classes[i]].length
	match id:
		MENU_CENTRE:
			follow = false
			main.rig.set_focus_target(p)
		MENU_ZOOM:
			follow = false
			main.rig.focus_on(p, clampf(length * 8.0, 400.0, 1.0e6))
		MENU_FOLLOW:
			follow_ship(i)
		MENU_SELECT:
			main.selected.clear()
			main.selected[i] = true
		MENU_ADD:
			main.selected[i] = true
		MENU_ATTACK, MENU_RAM:
			var screen: Variant = main._screen_pos(i)
			if screen != null:
				if id == MENU_ATTACK:
					main._order_attack(screen)
				else:
					main._order_ram(screen)


func _ship_near(mouse: Vector2, radius := 28.0) -> int:
	var best := -1
	var best_d := radius
	for i in main.ship_sides.size():
		if main.ship_flags.size() > i and main.ship_flags[i] == 3:
			continue
		if main.ship_sides[i] != 0 and not _visible_enemy(i):
			continue
		var sp: Variant = main._screen_pos(i)
		if sp != null and (sp as Vector2).distance_to(mouse) < best_d:
			best_d = (sp as Vector2).distance_to(mouse)
			best = i
	return best


func _visible_enemy(i: int) -> bool:
	return main.god_view or (main.seen.has(i) and main.seen[i][1])


# --- per frame ---------------------------------------------------------------------------

# --- health bars (Homeworld-style: on selected and hovered ships only) ---------------------

const BAR_W := 30.0
const BAR_H := 4.0
var _bars := Control.new()
var _bar_list: Array = []        # [screen pos, structure fraction, shield fraction or -1, enemy?]


func _collect_bars() -> void:
	_bar_list.clear()
	var cam: Camera3D = main.rig.camera
	var ships: Array = main.selected.keys()
	if _hover >= 0 and not main.selected.has(_hover):
		ships.append(_hover)
	for i in ships:
		if main.ship_flags.size() > i and main.ship_flags[i] >= 3:
			continue
		var enemy: bool = main.ship_sides[i] != 0
		if enemy and (not _visible_enemy(i) or not main.classified(i)):
			continue
		var s: Dictionary = _status[i] if _status.has(i) else main.sim.get_ship_status(i)
		var p: Vector3 = main._ship_position(main.curr_xf, i)
		if cam.is_position_behind(p):
			continue
		var frac: float = s.structure / maxf(s.structure_max, 1.0)
		var sh: float = s.shield / s.shield_max if s.get("shield_max", 0.0) > 0.0 else -1.0
		_bar_list.append([cam.unproject_position(p), frac, sh, enemy])
	_bars.queue_redraw()


func _draw_bars() -> void:
	for b in _bar_list:
		var at: Vector2 = b[0] + Vector2(-BAR_W * 0.5, -16.0)
		var frac: float = clampf(b[1], 0.0, 1.0)
		var col := Color(0.35, 1.0, 0.5)
		if frac < 0.25:
			col = Color(1.0, 0.3, 0.25)
		elif frac < 0.5:
			col = Color(1.0, 0.8, 0.25)
		if b[3]:
			col = col.lerp(Color(1.0, 0.45, 0.35), 0.5)  # enemies read warmer
		_bars.draw_rect(Rect2(at - Vector2(1, 1), Vector2(BAR_W + 2, BAR_H + 2)), Color(0, 0, 0, 0.6))
		_bars.draw_rect(Rect2(at, Vector2(BAR_W * frac, BAR_H)), col)
		if b[2] >= 0.0:
			var sa := at + Vector2(0, -BAR_H)
			_bars.draw_rect(Rect2(sa, Vector2(BAR_W * clampf(b[2], 0.0, 1.0), 2.0)), Color(0.45, 0.7, 1.0))


## Level 2: sensor rings, coverage and sees-lines.
func tactical() -> bool:
	return stage >= 2


func _process(delta: float) -> void:
	if main == null or main.classes.is_empty():
		return
	_status_age += delta
	if _status_age >= STATUS_REFRESH:
		_status_age = 0.0
		_refresh_status()
		if tactical():
			_rebuild_coverage()
	_update_follow()
	_sample_trails()

	_mesh.clear_surfaces()
	_used_labels = 0
	_placed.clear()
	var lines := PackedVector3Array()
	var colors := PackedColorArray()
	var vel: PackedFloat32Array = main.sim.get_ship_velocities()
	var full := stage >= 1
	var sensors := tactical()
	_layer.visible = show_tags
	_hover = _ship_near(get_viewport().get_mouse_position(), HOVER_RADIUS)
	_draw_motion(lines, colors, vel, full)
	if sensors:
		_draw_coverage(lines, colors)
	_draw_selected(lines, colors, vel, full, sensors)   # first, so its tags win the declutter
	_draw_contacts(lines, colors, full, sensors)
	_draw_relays(lines, colors, full, sensors)
	_collect_bars()
	_draw_compass(lines, colors, delta)
	for k in range(_used_labels, _labels.size()):
		_labels[k].visible = false
	if lines.is_empty():
		return
	_mesh.surface_begin(Mesh.PRIMITIVE_LINES)
	for k in lines.size():
		_mesh.surface_set_color(colors[k])
		_mesh.surface_add_vertex(lines[k])
	_mesh.surface_end()


func _refresh_status() -> void:
	# Friendly ships only: coverage rings and tags. Also reports ships handing back to their script.
	for i in main.ship_sides.size():
		if main.ship_sides[i] != 0:
			continue
		if main.ship_flags.size() > i and main.ship_flags[i] == 3:
			_status.erase(i)
			continue
		var s: Dictionary = main.sim.get_ship_status(i)
		_status[i] = s
		_had_order[i] = s.player_order


func _update_follow() -> void:
	if not follow:
		_follow_ship = -1
		return
	if _follow_ship >= 0:
		if main.ship_flags[_follow_ship] == 3 or (main.ship_sides[_follow_ship] != 0 and not _visible_enemy(_follow_ship)):
			follow = false
			return
		main.rig.set_focus_target(main._ship_position(main.curr_xf, _follow_ship))
	elif main.selected.is_empty():
		follow = false
	else:
		main.rig.set_focus_target(main._selection_centroid())


func _sample_trails() -> void:
	var now: float = main.sim.get_time()
	if now - _last_trail_time < TRAIL_STEP:
		if now < _last_trail_time:
			_last_trail_time = now  # sim restarted
		return
	_last_trail_time = now
	var o: Vector3 = main.world_origin
	for i in main.ship_sides.size():
		if not _shown(i):
			_trails.erase(i)  # no trail through the fog: only what we actually watched
			continue
		var t: Array = _trails.get(i, [])
		t.append(main._ship_position(main.curr_xf, i) + o)
		if t.size() > TRAIL_POINTS:
			t.pop_front()
		_trails[i] = t


# --- drawing -----------------------------------------------------------------------------

func _line(lines: PackedVector3Array, colors: PackedColorArray, a: Vector3, b: Vector3, c: Color, c2 := Color(0, 0, 0, -1)) -> void:
	lines.append(a)
	lines.append(b)
	colors.append(c)
	colors.append(c if c2.a < 0.0 else c2)


func _ring(lines: PackedVector3Array, colors: PackedColorArray, at: Vector3, r: float, c: Color, axis := 0, segs := 64) -> void:
	# axis 0: flat (horizontal), 1: vertical facing x, 2: vertical facing z
	var prev := Vector3.ZERO
	for k in segs + 1:
		var t := TAU * k / segs
		var p: Vector3
		match axis:
			0: p = at + Vector3(cos(t) * r, 0, sin(t) * r)
			1: p = at + Vector3(0, cos(t) * r, sin(t) * r)
			_: p = at + Vector3(cos(t) * r, sin(t) * r, 0)
		if k > 0:
			_line(lines, colors, prev, p, c)
		prev = p


func _shown(i: int) -> bool:
	if main.ship_flags.size() > i and main.ship_flags[i] == 3:
		return false
	return main.ship_sides[i] == 0 or _visible_enemy(i)


func _draw_motion(lines: PackedVector3Array, colors: PackedColorArray, vel: PackedFloat32Array, full: bool) -> void:
	var o: Vector3 = main.world_origin
	var lead := LEAD_SECONDS if full else CALM_LEAD_SECONDS
	for i in main.ship_sides.size():
		if not _shown(i):
			continue
		if not full and not main.selected.has(i) and i != _hover:
			continue
		var side_col: Color = main.SIDE_COLORS[main.ship_sides[i]]
		var p: Vector3 = main._ship_position(main.curr_xf, i)
		var v := Vector3(vel[i * 3], vel[i * 3 + 1], vel[i * 3 + 2])
		if v.length() > 1.0:
			_line(lines, colors, p, p + v * lead, Color(side_col, 0.7 if full else 0.45), Color(side_col, 0.03))
		var t: Array = _trails.get(i, [])
		var n := t.size()
		var first := 0 if full else maxi(0, n - CALM_TRAIL_POINTS)
		var prev := p
		for k in range(n - 1, first - 1, -1):
			var q: Vector3 = t[k] - o
			var a := (0.4 if full else 0.25) * float(k + 1 - first) / float(n - first)
			_line(lines, colors, prev, q, Color(side_col, a))
			prev = q


func _draw_coverage(lines: PackedVector3Array, colors: PackedColorArray) -> void:
	# The fleet's blended sensor coverage: the outline of the union of every ship's sensor circle,
	# flattened onto the horizontal plane. Rebuilt with the status refresh, kept in map coordinates.
	var o: Vector3 = main.world_origin
	for k in range(0, _coverage.size(), 2):
		_line(lines, colors, _coverage[k] - o, _coverage[k + 1] - o, COL_COVERAGE)


func _rebuild_coverage() -> void:
	_coverage.clear()
	var o: Vector3 = main.world_origin
	var centres: Array[Vector3] = []
	var radii: Array[float] = []
	for i in _status:
		var r: float = _status[i].sensor_range
		if r > 0.0:
			centres.append(main._ship_position(main.curr_xf, i) + o)
			radii.append(r)
	var segs := 72
	for a in centres.size():
		var c := centres[a]
		var r := radii[a]
		var prev := Vector3.ZERO
		var prev_out := false
		for k in segs + 1:
			var t := TAU * k / segs
			var p := Vector3(c.x + cos(t) * r, c.y, c.z + sin(t) * r)
			var out := true
			for b in centres.size():
				if b != a:
					var dx := p.x - centres[b].x
					var dz := p.z - centres[b].z
					if dx * dx + dz * dz < radii[b] * radii[b]:
						out = false
						break
			if k > 0 and out and prev_out:
				_coverage.append(prev)
				_coverage.append(p)
			prev = p
			prev_out = out


func _draw_contacts(lines: PackedVector3Array, colors: PackedColorArray, full: bool, sensors: bool) -> void:
	var t: PackedFloat32Array = main.sim.get_tracks(0, main.world_origin)
	var cam: Camera3D = main.rig.camera
	for k in t.size() / 8:
		var o := k * 8
		var ship := int(t[o])
		if main.ship_flags.size() > ship and main.ship_flags[ship] == 3:
			continue
		var p := Vector3(t[o + 1], t[o + 2], t[o + 3])
		var age := t[o + 4]
		var fresh := t[o + 5] > 0.5
		var bands := int(t[o + 6])
		var err := t[o + 7]
		# Only eye, radar and lidar tell the class; heat, EM and grav give an unknown blip.
		var role: String = main.classes[main.ship_classes[ship]].role if (bands & 64 or main.god_view) else "unknown"
		var how := Hud.band_names(bands & 63)
		var size := _screen_size(p) * 10.0
		# Calm: a contact is one small ring; its tag shows on hover or in tactical view.
		var tagged := full or ship == _hover or (not fresh and cam.unproject_position(p).distance_to(get_viewport().get_mouse_position()) < HOVER_RADIUS)
		if fresh:
			var col := COL_CONTACT if bands & 64 else COL_BLIP
			_ring(lines, colors, p, size, col, 0, 24)
			# Uncertainty: where it may really be, when that is wider than the marker.
			if err > size * 1.5:
				_ring(lines, colors, p, err, Color(col, 0.35), 0, 48)
				if sensors:
					_ring(lines, colors, p, err, Color(col, 0.35), 2, 48)
			elif sensors:
				_ring(lines, colors, p, size, col, 2, 24)
			if tagged:
				var txt := "%s  (%s)" % [role, how]
				if err >= 100.0:
					txt += "  ±%s" % ("%.1f km" % (err / 1000.0) if err >= 1000.0 else "%d m" % roundi(err))
				_label(p, txt, Color(1.0, 0.55, 0.45) if bands & 64 else Color(1.0, 0.7, 0.4), cam, Vector2(10, -8))
		else:
			var r := 300.0 + age * LOST_GROWTH
			_ring(lines, colors, p, r, COL_LOST if sensors else Color(COL_LOST, 0.3), 0, 48)
			if sensors:
				_ring(lines, colors, p, r, COL_LOST, 2, 48)
			if tagged:
				_label(p, "%s?  lost %ds" % [role, int(age)], Color(0.75, 0.68, 0.62), cam, Vector2(10, -8))


## Subspace relays (docs/uplink.md): the capture sphere, coloured by who holds it, and in sensors
## view the range inside which ships join the uplink through it with no order delay.
func _draw_relays(lines: PackedVector3Array, colors: PackedColorArray, full: bool, sensors: bool) -> void:
	var cam: Camera3D = main.rig.camera
	var relays: Array = main.sim.get_relays(main.world_origin)
	var mouse := get_viewport().get_mouse_position()
	for k in relays.size():
		var r: Dictionary = relays[k]
		var p: Vector3 = r.position
		var side: int = r.side
		var col: Color = COL_RELAY_FREE if side < 0 else (Color(0.35, 0.82, 1.0, 0.7) if side == 0 else Color(1.0, 0.42, 0.3, 0.7))
		_ring(lines, colors, p, r.radius, col, 0, 48)
		_ring(lines, colors, p, r.radius, Color(col, col.a * 0.6), 2, 48)
		var marker := _screen_size(p) * 6.0
		_line(lines, colors, p - Vector3(marker, 0, 0), p + Vector3(marker, 0, 0), col)
		_line(lines, colors, p - Vector3(0, marker, 0), p + Vector3(0, marker, 0), col)
		if sensors:
			_ring(lines, colors, p, r.range, Color(col, 0.18), 0, 96)
		var near: bool = not cam.is_position_behind(p) and cam.unproject_position(p).distance_to(mouse) < HOVER_RADIUS * 2.0
		if full or sensors or near:
			var who := "free" if side < 0 else ("ours: no order delay within %.0f km" % (r.range / 1000.0) if side == 0 else "enemy")
			_label(p, "Relay %d  %s" % [k, who], Color(col, 1.0), cam, Vector2(10, -8))


func _draw_selected(lines: PackedVector3Array, colors: PackedColorArray, vel: PackedFloat32Array, full: bool, sensors: bool) -> void:
	var cam: Camera3D = main.rig.camera
	var aims: PackedInt32Array = main.sim.get_ship_aims()
	var tracks: PackedFloat32Array = main.sim.get_tracks(0, main.world_origin)
	var single: bool = main.selected.size() == 1
	var count := 0
	# Calm: several ships share one tag at their centre; a ship gets its own on hover.
	if not full and not single:
		_group_tag(vel, cam)
	if not full and _hover >= 0 and main.ship_sides[_hover] == 0 and _status.has(_hover) and not single:
		var hv := Vector3(vel[_hover * 3], vel[_hover * 3 + 1], vel[_hover * 3 + 2])
		_label(main._ship_position(main.curr_xf, _hover), _tag(_hover, _status[_hover], hv.length()), Color(0.8, 0.95, 1.0), cam, Vector2(12, 6))
	for i in main.selected:
		if not _status.has(i):
			continue
		count += 1
		var s: Dictionary = _status[i]
		var p: Vector3 = main._ship_position(main.curr_xf, i)
		var v := Vector3(vel[i * 3], vel[i * 3 + 1], vel[i * 3 + 2])
		if full or single:
			_label(p, _tag(i, s, v.length()), Color(0.8, 0.95, 1.0), cam, Vector2(12, 6))
		var aim: int = aims[i] if i < aims.size() else -1
		if aim >= 0 and _visible_enemy(aim):
			_line(lines, colors, p, main._ship_position(main.curr_xf, aim), COL_AIM)
		var g: float = _gun_range.get(main.ship_classes[i], 0.0)
		if g > 0.0 and (single or (sensors and count <= DETAIL_MAX)):
			_ring(lines, colors, p, g, COL_GUNS, 0, 64)
		if not sensors or count > DETAIL_MAX:
			continue
		var r: float = s.sensor_range
		if r > 0.0:
			_ring(lines, colors, p, r, COL_SENSOR, 0, 96)
			_ring(lines, colors, p, r * FIGHTER_FACTOR, COL_SENSOR_INNER, 0, 64)
		# What this ship sees itself (inside its visual range for that hull) or only over the uplink.
		for k in tracks.size() / 8:
			var o := k * 8
			if tracks[o + 5] < 0.5:
				continue
			var e := int(tracks[o])
			var ep := Vector3(tracks[o + 1], tracks[o + 2], tracks[o + 3])
			var own: float = r * sqrt(main.classes[main.ship_classes[e]].length / 250.0)
			if p.distance_to(ep) <= own:
				_line(lines, colors, p, ep, COL_SEES)
			elif s.linked:
				_line(lines, colors, p, ep, COL_SHARED)


var _hover := -1                 # ship under the cursor (calm view), or -1


# --- focus compass ----------------------------------------------------------------------------

const COMPASS_SIZE := 0.06       # radius as a fraction of the camera distance
var _compass_glow := 0.0         # 0..1: brighter while the camera moves, fades when it stops
var _cam_was := Vector4.ZERO     # focus xz, yaw, distance last frame


## A faint ring on the horizontal plane at the point the camera orbits, with north marked, so
## you keep your bearings in 3D. It brightens while the camera turns or pans, then fades back.
func _draw_compass(lines: PackedVector3Array, colors: PackedColorArray, delta: float) -> void:
	var rig: CameraRig = main.rig
	var now := Vector4(rig.focus.x, rig.focus.z, rig.yaw, log(rig.distance))
	var moved := (now - _cam_was).abs()
	var moving := moved.w > 0.002 or moved.z > 0.002 or Vector2(moved.x, moved.y).length() > rig.distance * 0.002
	_cam_was = now
	_compass_glow = 1.0 if moving else maxf(0.0, _compass_glow - delta * 0.8)
	if not show_tags or main.sensors.active:
		return
	var a := 0.1 + 0.4 * _compass_glow
	var c := Color(0.6, 0.8, 1.0, a)
	var r := rig.distance * COMPASS_SIZE
	var f := rig.focus
	_ring(lines, colors, f, r, c, 0, 48)
	for k in 4:
		var dir := Vector3(sin(k * PI * 0.5), 0, -cos(k * PI * 0.5))   # N (-Z), E, S, W
		var inner := 0.6 if k == 0 else 0.8
		_line(lines, colors, f + dir * r * inner, f + dir * r * (1.25 if k == 0 else 1.1), Color(c, a * (1.6 if k == 0 else 1.0)))
	_line(lines, colors, f - Vector3(r * 0.08, 0, 0), f + Vector3(r * 0.08, 0, 0), c)
	_line(lines, colors, f - Vector3(0, 0, r * 0.08), f + Vector3(0, 0, r * 0.08), c)
	if _compass_glow > 0.05:
		_label(f + Vector3(0, 0, -r * 1.4), "N", Color(0.6, 0.8, 1.0, 0.3 + 0.6 * _compass_glow), rig.camera, Vector2(-4, -8))


## One tag for the whole selection at its centre: "4 Halberd  100 m/s  your order  cold".
func _group_tag(vel: PackedFloat32Array, cam: Camera3D) -> void:
	var by_class := {}
	var speed := 0.0
	var n := 0
	var order := 0
	var cut := 0
	var cold := 0
	var hold := 0
	var cruise := 0
	for i in main.selected:
		if not _status.has(i):
			continue
		var s: Dictionary = _status[i]
		n += 1
		var name: String = main.classes[main.ship_classes[i]].name
		by_class[name] = by_class.get(name, 0) + 1
		speed += Vector3(vel[i * 3], vel[i * 3 + 1], vel[i * 3 + 2]).length()
		if not s.linked and not s.mothership: cut += 1
		elif s.player_order: order += 1
		if s.cold: cold += 1
		if s.hold_fire: hold += 1
		if s.cruise > 0: cruise += 1
	if n == 0:
		return
	var parts := []
	for c in by_class:
		parts.append("%d %s" % [by_class[c], c])
	var t := ", ".join(parts) + "  %d m/s" % roundi(speed / n)
	if cruise > 0: t += "  %s" % ("CRUISE" if cruise == n else "%d cruise" % cruise)
	if cut > 0: t += "  %s" % ("NO UPLINK" if cut == n else "%d no uplink" % cut)
	elif order > 0: t += "  your order"
	else: t += "  script"
	if cold > 0: t += "  cold" if cold == n else "  %d cold" % cold
	if hold > 0: t += "  hold fire" if hold == n else "  %d hold fire" % hold
	var stance: String = main.selection_stance()
	if stance != "neutral": t += "  " + (stance if stance != "" else "mixed stance")
	_label(main._selection_centroid(), t, Color(0.8, 0.95, 1.0), cam, Vector2(16, 10))


func _tag(i: int, s: Dictionary, speed: float) -> String:
	var parts := ["%s %d" % [main.classes[main.ship_classes[i]].name, i]]
	match int(s.cruise):
		1: parts.append("SPOOLING")
		2: parts.append("CRUISE %.1f km/s" % (s.cruise_speed_now / 1000.0))
		_: parts.append("%d m/s" % roundi(speed))
	if not s.linked and not s.mothership:
		parts.append("NO UPLINK (own script)")
	elif s.player_order:
		parts.append("your order")
	else:
		parts.append("script: %s" % s.script.replace(":", ", "))
	if s.cold:
		parts.append("cold")
	if s.hold_fire:
		parts.append("hold fire")
	return "  ".join(parts)


func _screen_size(p: Vector3) -> float:
	# Metres per pixel at p, roughly: keeps rings a steady size on screen.
	var cam: Camera3D = main.rig.camera
	var d := cam.global_position.distance_to(p)
	return d * tan(deg_to_rad(cam.fov) * 0.5) * 2.0 / maxf(get_viewport().get_visible_rect().size.y, 1.0)


func _label(p: Vector3, text: String, c: Color, cam: Camera3D, offset: Vector2) -> void:
	if cam.is_position_behind(p):
		return
	if _used_labels >= _labels.size():
		var l := Label.new()
		l.mouse_filter = Control.MOUSE_FILTER_IGNORE
		l.add_theme_font_size_override("font_size", 12)
		l.add_theme_color_override("font_outline_color", Color(0, 0, 0, 0.8))
		l.add_theme_constant_override("outline_size", 3)
		_layer.add_child(l)
		_labels.append(l)
	# Declutter: nudge a tag down past ones already placed this frame; drop it if it still overlaps.
	var at := cam.unproject_position(p) + offset
	var font := ThemeDB.fallback_font
	var box := Rect2(at, Vector2(font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, 12).x if font else text.length() * 7.0, 15))
	for attempt in 4:
		var hit := false
		for r in _placed:
			if r.intersects(box):
				hit = true
				break
		if not hit:
			break
		box.position.y += 15
		if attempt == 3:
			return
	_placed.append(box)
	var lab := _labels[_used_labels]
	_used_labels += 1
	lab.visible = true
	lab.text = text
	lab.add_theme_color_override("font_color", c)
	lab.position = box.position
