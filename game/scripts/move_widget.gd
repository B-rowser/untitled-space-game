## Homeworld-style 3D move order. Greybox: plain lines, no art.
##
## Right click (main.gd calls begin) opens a move disc on the horizontal plane through the
## selection. Moving the mouse slides the target over that plane. Holding Shift locks the
## point on the plane and mouse up/down sets the altitude (a vertical stalk shows it); letting
## go of Shift keeps the new altitude, and the disc follows the mouse at that height.
## Left click confirms, right click or Esc cancels. Opened with Ctrl held (Ctrl + right click),
## the disc starts from where the selection's queued orders end and the move is queued
## (order_queue.gd) rather than given at once.
##
## A readout by the target gives the distance, the height change and a rough arrival time for the
## slowest ship (on the cruise drive for long moves), and warns when the straight line crosses
## an asteroid.
##
## While the widget is open it draws a grid at the selection's height, drop-lines from each
## selected ship to that plane, and a ghost marker at each ship's destination. Ships with an
## order from here keep a move line to their destination while they are selected.
## Orders go out through sim.order_move only; the sim is not touched otherwise.
class_name MoveWidget
extends Node3D

const COL_DISC := Color(0.45, 1.0, 0.6, 0.9)
const COL_GRID := Color(0.45, 0.75, 1.0, 0.13)
const COL_DROP := Color(0.6, 0.8, 1.0, 0.45)
const COL_GHOST := Color(0.75, 1.0, 0.8, 0.85)
const COL_ORDER := Color(0.45, 1.0, 0.6, 0.35)
const COL_STALK := Color(1.0, 0.85, 0.35, 0.95)
const MIN_RANGE := 60000.0         # m; a ray grazing the plane is clamped to this (more when zoomed out)
const HEIGHT_PER_PIXEL := 0.004    # altitude change per pixel, as a fraction of camera distance
const OFFSET_LIMIT := 8000.0       # formation offsets kept within this of the centroid

var main: Node                     # main.gd; gives the sim, camera rig, selection and ship positions
var active := false
var _center := Vector3.ZERO        # selection centroid when the widget opened
var _height := 0.0                 # altitude offset of the target above _center.y
var _target := Vector3.ZERO        # current destination of the centroid
var _height_mode := false
var _ships: Array = []             # [ship index, offset from centroid]
var _orders := {}                  # ship index -> destination of the last move given here
var queued := false                # Ctrl: this move goes on the end of each ship's queue
var _eta := 0.0                    # s, rough arrival time of the slowest selected ship
var _rocks := PackedFloat32Array() # asteroids, map coords: x y z r
var _crosses := false              # the straight line from the selection hits a rock

var _mesh := ImmediateMesh.new()
var _label := Label.new()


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
	var layer := CanvasLayer.new()
	add_child(layer)
	_label.add_theme_color_override("font_color", COL_DISC)
	_label.add_theme_font_size_override("font_size", 13)
	_label.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_label.visible = false
	layer.add_child(_label)


## Open the widget for the current selection, with the cursor at screen.
func begin(screen: Vector2, queue := false) -> void:
	if main.selected.is_empty():
		return
	queued = queue
	_center = main._selection_centroid()
	if queued:
		# Start from where the queued orders leave the selection.
		var c := Vector3.ZERO
		for i in main.selected:
			c += main.queue.last_point(i)
		_center = c / main.selected.size()
	_read_speeds()
	_height = 0.0
	_height_mode = Input.is_key_pressed(KEY_SHIFT)
	_ships.clear()
	var here: Vector3 = main._selection_centroid()
	for i in main.selected:
		var p: Vector3 = main._ship_position(main.curr_xf, i)
		_ships.append([i, (p - here).limit_length(OFFSET_LIMIT)])
	_target = _center
	active = true
	_follow_cursor(screen)


func cancel() -> void:
	active = false
	_height_mode = false
	_label.visible = false


## The view's origin moved by `d` (floating origin): shift everything held in view space.
func shift_origin(d: Vector3) -> void:
	_center += d
	_target += d
	for i in _orders:
		_orders[i] += d


## A ship was told to stop or given another order (or is gone): drop its move line and its queue.
func forget(ship: int) -> void:
	_orders.erase(ship)
	if main != null and main.queue != null:
		main.queue.clear_ship(ship)


## A move went out from elsewhere (the order queue): draw its line like one given here.
func remember(ship: int, dest: Vector3) -> void:
	_orders[ship] = dest


## The destination of the ship's current move (view coords), or null.
func destination(ship: int) -> Variant:
	return _orders.get(ship)


func _confirm() -> void:
	for s in _ships:
		var i: int = s[0]
		var dest: Vector3 = main.clamp_to_map(_target + s[1])
		if queued:
			main.queue.add(i, {"kind": "move", "pos": dest + main.world_origin})
			continue
		main.queue.clear_ship(i)
		main.sim.order_move(i, dest, main.world_origin)
		_orders[i] = dest
	main.hud.flash_order(_target)
	if queued:
		main.hud.show_report("Waypoint queued (%d ships)" % _ships.size())
	cancel()


func _unhandled_input(event: InputEvent) -> void:
	if not active:
		return
	if event is InputEventKey:
		if event.keycode == KEY_ESCAPE and event.pressed:
			cancel()
			get_viewport().set_input_as_handled()
		elif event.keycode == KEY_SHIFT:
			_set_height_mode(event.pressed)
	elif event is InputEventMouseButton and event.pressed:
		if event.button_index == MOUSE_BUTTON_LEFT and not event.alt_pressed:
			_confirm()
			get_viewport().set_input_as_handled()
		elif event.button_index == MOUSE_BUTTON_RIGHT:
			cancel()
			get_viewport().set_input_as_handled()
	elif event is InputEventMouseMotion:
		if _height_mode:
			_height -= event.relative.y * main.rig.distance * HEIGHT_PER_PIXEL
			_target.y = _center.y + _height
		else:
			_follow_cursor(event.position)


func _set_height_mode(on: bool) -> void:
	if on == _height_mode:
		return
	_height_mode = on
	if not on:
		# Back to sliding on the (now raised) plane: put the cursor where the target is so it doesn't jump.
		var cam: Camera3D = main.rig.camera
		if not cam.is_position_behind(_target):
			Input.warp_mouse(cam.unproject_position(_target))


func _follow_cursor(screen: Vector2) -> void:
	var cam: Camera3D = main.rig.camera
	var from := cam.project_ray_origin(screen)
	var dir := cam.project_ray_normal(screen)
	var y := _center.y + _height
	var hit = Plane(Vector3.UP, y).intersects_ray(from, dir)
	if hit == null:
		return  # looking away from the plane: keep the last point
	var flat := Vector3(hit.x - _center.x, 0.0, hit.z - _center.z).limit_length(maxf(MIN_RANGE, main.rig.distance * 20.0))
	_target = Vector3(_center.x + flat.x, y, _center.z + flat.z)


# --- drawing -----------------------------------------------------------------------------

func _process(_delta: float) -> void:
	if active and main.selected.is_empty():
		cancel()
	_mesh.clear_surfaces()
	var lines := PackedVector3Array()
	var colors := PackedColorArray()
	_draw_orders(lines, colors)
	if active:
		_draw_widget(lines, colors)
	if lines.is_empty():
		return
	_mesh.surface_begin(Mesh.PRIMITIVE_LINES)
	for k in lines.size():
		_mesh.surface_set_color(colors[k])
		_mesh.surface_add_vertex(lines[k])
	_mesh.surface_end()


func _line(lines: PackedVector3Array, colors: PackedColorArray, a: Vector3, b: Vector3, c: Color) -> void:
	lines.append(a)
	lines.append(b)
	colors.append(c)
	colors.append(c)


func _circle(lines: PackedVector3Array, colors: PackedColorArray, at: Vector3, r: float, c: Color, segs := 64) -> void:
	var prev := at + Vector3(r, 0, 0)
	for k in range(1, segs + 1):
		var t := TAU * k / segs
		var p := at + Vector3(cos(t) * r, 0, sin(t) * r)
		_line(lines, colors, prev, p, c)
		prev = p


func _cross(lines: PackedVector3Array, colors: PackedColorArray, at: Vector3, s: float, c: Color) -> void:
	_line(lines, colors, at - Vector3(s, 0, 0), at + Vector3(s, 0, 0), c)
	_line(lines, colors, at - Vector3(0, 0, s), at + Vector3(0, 0, s), c)
	_line(lines, colors, at - Vector3(0, s, 0), at + Vector3(0, s, 0), c)


func _marker_size(at: Vector3) -> float:
	# Roughly constant on screen: a fraction of the distance to the camera.
	return maxf(2.0, main.rig.camera.global_position.distance_to(at) * 0.012)


func _draw_orders(lines: PackedVector3Array, colors: PackedColorArray) -> void:
	# Move lines for selected ships that still have an order from this widget.
	var done := []
	for i in _orders:
		if i < main.ship_flags.size() and main.ship_flags[i] >= 3:
			done.append(i)
			continue
		var p: Vector3 = main._ship_position(main.curr_xf, i)
		var dest: Vector3 = _orders[i]
		var arrive: float = maxf(30.0, main.classes[main.ship_classes[i]].length)
		if p.distance_to(dest) < arrive:
			done.append(i)
			continue
		if main.selected.has(i):
			_line(lines, colors, p, dest, COL_ORDER)
			_cross(lines, colors, dest, _marker_size(dest) * 0.5, COL_ORDER)
	for i in done:
		_orders.erase(i)


func _draw_widget(lines: PackedVector3Array, colors: PackedColorArray) -> void:
	var base := _center
	var flat_target := Vector3(_target.x, base.y, _target.z)
	var radius := maxf(base.distance_to(flat_target), 1.0)

	# Grid at the selection's height, sized to the disc.
	var extent := maxf(radius * 1.25, 800.0)
	var step := pow(10.0, floor(log(extent / 4.0) / log(10.0)))
	if extent / step > 12.0:
		step *= 2.0
	var n := int(ceil(extent / step))
	var gx := snappedf(base.x, step)
	var gz := snappedf(base.z, step)
	for k in range(-n, n + 1):
		var x := gx + k * step
		var z := gz + k * step
		_line(lines, colors, Vector3(x, base.y, gz - n * step), Vector3(x, base.y, gz + n * step), COL_GRID)
		_line(lines, colors, Vector3(gx - n * step, base.y, z), Vector3(gx + n * step, base.y, z), COL_GRID)

	# Disc: range ring around the selection with a line out to the target, on the target's plane.
	var disc := Vector3(base.x, _target.y, base.z)
	_circle(lines, colors, disc, radius, COL_DISC)
	if absf(_height) > 0.5:
		_circle(lines, colors, base, radius, Color(COL_DISC, 0.25))
		_line(lines, colors, base, disc, Color(COL_STALK, 0.5))
	_line(lines, colors, disc, _target, COL_DISC)
	_line(lines, colors, base, _target, Color(COL_DISC, 0.5))

	# Stalk: from the selection plane up or down to the target.
	var s := _marker_size(_target)
	_circle(lines, colors, flat_target, s, COL_STALK, 24)
	_line(lines, colors, flat_target, _target, COL_STALK)
	_circle(lines, colors, _target, s * 0.6, COL_STALK, 24)

	# Drop-lines and ghost destinations for each ship.
	for sh in _ships:
		var i: int = sh[0]
		if not main.selected.has(i):
			continue
		var p: Vector3 = main._ship_position(main.curr_xf, i)
		_line(lines, colors, p, Vector3(p.x, base.y, p.z), COL_DROP)
		_circle(lines, colors, Vector3(p.x, base.y, p.z), _marker_size(p) * 0.3, COL_DROP, 12)
		var ghost: Vector3 = _target + sh[1]
		_line(lines, colors, p, ghost, Color(COL_GHOST, 0.18))
		_cross(lines, colors, ghost, _marker_size(ghost) * 0.4, COL_GHOST)

	# Readout next to the cursor target: range, altitude change, arrival time, rocks in the way.
	var cam: Camera3D = main.rig.camera
	if cam.is_position_behind(_target):
		_label.visible = false
	else:
		var d := base.distance_to(_target)
		_label.visible = true
		_label.text = "%s  %s%s" % [_fmt(d), "+" if _height >= 0.0 else "-", _fmt(absf(_height))]
		_label.text += "   ETA %s" % _fmt_time(eta(d))
		if _height_mode:
			_label.text += "  [height]"
		if queued:
			_label.text += "  [queued]"
		_crosses = crosses_rock(base, _target)
		if _crosses:
			_label.text += "\nCROSSES AN ASTEROID: ships will route round it"
		_label.add_theme_color_override("font_color", Color(1.0, 0.75, 0.3) if _crosses else COL_DISC)
		_label.position = cam.unproject_position(_target) + Vector2(14, -22)


# --- readouts --------------------------------------------------------------------------------

# Cruise drive figures from the sim (battle.h): long moves spool, then burn on the torch.
const CRUISE_MIN := 30000.0        # m: moves longer than this use the cruise drive
const CRUISE_SPOOL := 8.0          # s
const CRUISE_SPEED := 10000.0      # m/s
const CRUISE_ACCEL := 50.0         # m/s², held to the crew's g tolerance
var _speeds: Array = []            # per selected ship: [accel now, combat speed, cruise accel]


func _read_speeds() -> void:
	_speeds.clear()
	if _rocks.is_empty():
		_rocks = main.sim.get_asteroids(Vector3.ZERO)
	for i in main.selected:
		var st: Dictionary = main.sim.get_ship_status(i)
		var cls: Dictionary = main.classes[main.ship_classes[i]]
		var cruise_a := CRUISE_ACCEL
		if st.g_tolerance > 0.0:
			cruise_a = minf(cruise_a, st.g_tolerance * 9.81)
		_speeds.append([maxf(st.accel, 0.01), maxf(cls.max_speed, 1.0), cruise_a])


## Rough time for the slowest selected ship to fly `d` metres from rest and stop: burn up to the
## top speed, coast, flip and burn down. A guide only; the autopilot and the rocks decide.
func eta(d: float) -> float:
	var worst := 0.0
	for sp in _speeds:
		var t: float
		if d > CRUISE_MIN:
			t = CRUISE_SPOOL + _trip(d, sp[2], CRUISE_SPEED)
		else:
			t = _trip(d, sp[0], sp[1])
		worst = maxf(worst, t)
	return worst


static func _trip(d: float, a: float, v: float) -> float:
	if d <= v * v / a:
		return 2.0 * sqrt(d / a)        # never reaches top speed
	return d / v + v / a


## True if the straight line a -> b (view coords) passes through an asteroid.
func crosses_rock(a: Vector3, b: Vector3) -> bool:
	var o: Vector3 = main.world_origin
	var pa := a + o
	var pb := b + o
	var ab := pb - pa
	var len2 := ab.length_squared()
	if len2 < 1.0:
		return false
	for k in _rocks.size() / 4:
		var c := Vector3(_rocks[k * 4], _rocks[k * 4 + 1], _rocks[k * 4 + 2])
		var r := _rocks[k * 4 + 3]
		var t := clampf((c - pa).dot(ab) / len2, 0.0, 1.0)
		if (pa + ab * t).distance_squared_to(c) < r * r:
			return true
	return false


static func _fmt_time(s: float) -> String:
	if s < 60.0:
		return "%d s" % roundi(s)
	if s < 3600.0:
		return "%d:%02d" % [int(s) / 60, int(s) % 60]
	return "%d h %02d m" % [int(s) / 3600, (int(s) % 3600) / 60]


func _fmt(m: float) -> String:
	return "%.1f km" % (m / 1000.0) if m >= 1000.0 else "%d m" % roundi(m)
