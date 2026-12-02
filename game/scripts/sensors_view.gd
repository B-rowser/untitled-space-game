## Sensors view (Space), after Homeworld's sensors manager: the camera pulls out to show the whole
## picture, ships shrink to their markers, and each cluster of ships becomes one "blob": a ring
## around the cluster with a foot dropped to a reference plane (so height reads in 3D) and a
## label saying what is in it. Our clusters are blue, enemy contacts red; a cluster in a battle
## takes the battle's colour (green winning, red losing). Click one of our blobs to select it
## (Shift adds); leave with Space, and the camera goes to the blob under the cursor, or back.
##
## Clusters are spatial: ships closer than a link distance (which grows with the zoom) join one
## blob. Enemies count only while we see them (or with god view). Reads the sim only.
class_name SensorsView
extends Node3D

const COL_OURS := Color(0.45, 0.85, 1.0)
const COL_ENEMY := Color(1.0, 0.4, 0.3)
const COL_GOOD := Color(0.45, 1.0, 0.6)
const COL_BAD := Color(1.0, 0.3, 0.25)
const COL_PLANE := Color(0.45, 0.7, 1.0, 0.10)
const MIN_VIEW := 150000.0       # m: never closer than this when entering
const LINK_MIN := 4000.0         # m: blob link distance floor
const LINK_FACTOR := 0.035       # link distance as a fraction of camera distance
const REFRESH := 0.25            # s between re-clustering

var main: Node
var active := false
var blobs: Array = []            # {side, ships, centre (view coords), radius, label, battle: -1/0/1}
var _saved := {}
var _mesh := ImmediateMesh.new()
var _layer := CanvasLayer.new()
var _draw := Control.new()
var _since := REFRESH
var _plane_y := 0.0
var _plane_c := Vector3.ZERO
var _plane_r := 0.0
var _hover := -1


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
	_layer.layer = 1
	add_child(_layer)
	_draw.set_anchors_preset(Control.PRESET_FULL_RECT)
	_draw.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_draw.draw.connect(_on_draw)
	_layer.add_child(_draw)
	_layer.visible = false


func toggle() -> void:
	if active:
		leave()
	else:
		enter()


func enter() -> void:
	if active:
		return
	active = true
	var rig: CameraRig = main.rig
	_saved = {"focus": rig.focus + main.world_origin, "distance": rig.distance, "pitch": rig.pitch}
	main.overlay.follow = false
	_recluster()
	# Frame everything we know about.
	var pts: Array[Vector3] = []
	for b in blobs:
		pts.append(b.centre)
	var c := Vector3.ZERO
	for p in pts:
		c += p
	c /= maxf(pts.size(), 1)
	var r := 0.0
	for b in blobs:
		r = maxf(r, b.centre.distance_to(c) + b.radius)
	rig.focus_on(c, clampf(r * 2.6, MIN_VIEW, rig.max_distance))
	rig.pitch = -0.8
	_layer.visible = true
	main.overlay.show_tags = false
	main.hud.show_report("Sensors view: click a blob to select it, Space to leave")


func leave() -> void:
	if not active:
		return
	active = false
	_layer.visible = false
	_mesh.clear_surfaces()
	main.overlay.show_tags = main.hud.visible
	var rig: CameraRig = main.rig
	if _hover >= 0 and _hover < blobs.size():
		var b: Dictionary = blobs[_hover]
		rig.focus_on(b.centre, clampf(b.radius * 5.0, 4000.0, 60000.0))
	elif not _saved.is_empty():
		rig.focus_on(_saved.focus - main.world_origin, _saved.distance)
	if not _saved.is_empty():
		rig.pitch = _saved.pitch


func _unhandled_input(event: InputEvent) -> void:
	if not active:
		return
	if event is InputEventMouseButton and event.pressed and event.button_index == MOUSE_BUTTON_LEFT \
			and main.pick_mode == "" and not event.alt_pressed:
		var k := _blob_at(event.position)
		if k >= 0 and blobs[k].side == 0:
			if not event.shift_pressed:
				main.selected.clear()
			for i in blobs[k].ships:
				main.selected[i] = true
			get_viewport().set_input_as_handled()


func _process(delta: float) -> void:
	if not active or main == null or main.classes.is_empty():
		return
	_since += delta
	if _since >= REFRESH:
		_since = 0.0
		_recluster()
	_hover = _blob_at(get_viewport().get_mouse_position())
	_draw_world()
	_draw.queue_redraw()


# --- clustering --------------------------------------------------------------------------

func _recluster() -> void:
	var link := maxf(LINK_MIN, main.rig.distance * LINK_FACTOR)
	var ours: Array = []
	var theirs: Array = []
	for i in main.ship_sides.size():
		if main.ship_flags.size() > i and main.ship_flags[i] >= 3:
			continue
		if main.ship_sides[i] == 0:
			ours.append([i, main._ship_position(main.curr_xf, i)])
		elif main.god_view:
			theirs.append([i, main._ship_position(main.curr_xf, i)])
		elif main.seen.has(i) and main.seen[i][1]:
			theirs.append([i, main.seen[i][0]])
	blobs = _cluster(ours, 0, link) + _cluster(theirs, 1, link)
	var battles: Array = main.pings.battles() if main.pings else []
	for b in blobs:
		for bt in battles:
			if bt.pos.distance_to(b.centre) < b.radius + Pings.BATTLE_CELL:
				b.battle = 1 if bt.good else 0
	# Reference plane: at the height of our fleet, centred on everything.
	_plane_y = 0.0
	var n := 0
	for p in ours:
		_plane_y += p[1].y
		n += 1
	_plane_y /= maxf(n, 1)
	_plane_c = Vector3.ZERO
	for b in blobs:
		_plane_c += b.centre
	_plane_c /= maxf(blobs.size(), 1)
	_plane_r = 0.0
	for b in blobs:
		_plane_r = maxf(_plane_r, Vector2(b.centre.x - _plane_c.x, b.centre.z - _plane_c.z).length() + b.radius)
	_plane_r = maxf(_plane_r * 1.15, 20000.0)


## Single-linkage clusters: [ship, position] pairs closer than `link` share a blob.
func _cluster(items: Array, side: int, link: float) -> Array:
	var n := items.size()
	var parent := PackedInt32Array()
	parent.resize(n)
	for a in n:
		parent[a] = a
	var l2 := link * link
	for a in n:
		for b in range(a + 1, n):
			if (items[a][1] as Vector3).distance_squared_to(items[b][1]) < l2:
				var ra := _root(parent, a)
				var rb := _root(parent, b)
				if ra != rb:
					parent[ra] = rb
	var groups := {}
	for a in n:
		var r := _root(parent, a)
		if not groups.has(r):
			groups[r] = []
		groups[r].append(items[a])
	var out := []
	for r in groups:
		var g: Array = groups[r]
		var c := Vector3.ZERO
		for it in g:
			c += it[1]
		c /= g.size()
		var rad := 0.0
		var ships := []
		for it in g:
			rad = maxf(rad, c.distance_to(it[1]))
			ships.append(it[0])
		out.append({"side": side, "ships": ships, "centre": c, "radius": rad + link * 0.35,
				"label": _label(ships, side), "battle": -1})
	return out


func _root(parent: PackedInt32Array, a: int) -> int:
	while parent[a] != a:
		parent[a] = parent[parent[a]]
		a = parent[a]
	return a


func _label(ships: Array, side: int) -> String:
	var by := {}
	for i in ships:
		var key: String = main.classes[main.ship_classes[i]].name if side == 0 else main.classes[main.ship_classes[i]].role
		by[key] = by.get(key, 0) + 1
	var keys := by.keys()
	keys.sort_custom(func(a, b): return by[a] > by[b])
	var parts := []
	for k in keys.slice(0, 3):
		parts.append("%d %s" % [by[k], k])
	if keys.size() > 3:
		parts.append("...")
	var head := ("%d ships" % ships.size()) if side == 0 else ("%d contact%s" % [ships.size(), "" if ships.size() == 1 else "s"])
	return head + "   " + ", ".join(parts)


# --- drawing ------------------------------------------------------------------------------

func _blob_colour(b: Dictionary) -> Color:
	if b.battle == 1:
		return COL_GOOD
	if b.battle == 0:
		return COL_BAD
	return COL_OURS if b.side == 0 else COL_ENEMY


func _draw_world() -> void:
	_mesh.clear_surfaces()
	_mesh.surface_begin(Mesh.PRIMITIVE_LINES)
	var cam: Camera3D = main.rig.camera
	var right := cam.global_transform.basis.x
	var up := cam.global_transform.basis.y
	# Reference plane: rings and spokes, like a sensors-manager grid.
	var pc := Vector3(_plane_c.x, _plane_y, _plane_c.z)
	for k in range(1, 5):
		_ring(pc, _plane_r * k / 4.0, Vector3.RIGHT, Vector3.BACK, COL_PLANE, 96)
	for k in 12:
		var a := TAU * k / 12.0
		_seg(pc, pc + Vector3(cos(a), 0, sin(a)) * _plane_r, COL_PLANE)
	for k in blobs.size():
		var b: Dictionary = blobs[k]
		var col := _blob_colour(b)
		var hot := k == _hover
		# The blob: a screen-facing ring, plus a fainter one a little larger for a halo.
		_ring(b.centre, b.radius, right, up, Color(col, 0.95 if hot else 0.7), 48)
		_ring(b.centre, b.radius * 1.08, right, up, Color(col, 0.25), 48)
		# The foot: down (or up) to the plane, with a small ring where it lands.
		var foot := Vector3(b.centre.x, _plane_y, b.centre.z)
		_seg(b.centre, foot, Color(col, 0.35))
		_ring(foot, b.radius * 0.5, Vector3.RIGHT, Vector3.BACK, Color(col, 0.35), 32)
	_mesh.surface_end()


func _seg(a: Vector3, b: Vector3, c: Color) -> void:
	_mesh.surface_set_color(c)
	_mesh.surface_add_vertex(a)
	_mesh.surface_set_color(c)
	_mesh.surface_add_vertex(b)


func _ring(at: Vector3, r: float, u: Vector3, v: Vector3, c: Color, segs: int) -> void:
	var prev := at + u * r
	for k in range(1, segs + 1):
		var t := TAU * k / segs
		var p := at + (u * cos(t) + v * sin(t)) * r
		_seg(prev, p, c)
		prev = p


func _blob_at(mouse: Vector2) -> int:
	var cam: Camera3D = main.rig.camera
	var best := -1
	var best_d := INF
	for k in blobs.size():
		var b: Dictionary = blobs[k]
		if cam.is_position_behind(b.centre):
			continue
		var s := cam.unproject_position(b.centre)
		var edge := cam.unproject_position(b.centre + cam.global_transform.basis.x * b.radius)
		var r := maxf(s.distance_to(edge), 12.0)
		var d := s.distance_to(mouse)
		if d < r and d < best_d:
			best_d = d
			best = k
	return best


func _on_draw() -> void:
	var cam: Camera3D = main.rig.camera
	var font := ThemeDB.fallback_font
	if font == null:
		return
	for k in blobs.size():
		var b: Dictionary = blobs[k]
		if cam.is_position_behind(b.centre):
			continue
		var s := cam.unproject_position(b.centre)
		var edge := cam.unproject_position(b.centre + cam.global_transform.basis.x * b.radius)
		var r := maxf(s.distance_to(edge), 12.0)
		var col := _blob_colour(b)
		var text: String = b.label
		if b.battle >= 0:
			text += "   BATTLE " + ("winning" if b.battle == 1 else "losing")
		var at := s + Vector2(r + 6.0, 4.0)
		var size := 13 if k == _hover else 12
		_draw.draw_string_outline(font, at, text, HORIZONTAL_ALIGNMENT_LEFT, -1, size, 3, Color(0, 0, 0, 0.8))
		_draw.draw_string(font, at, text, HORIZONTAL_ALIGNMENT_LEFT, -1, size, Color(col, 1.0 if k == _hover else 0.85))
	# Who's selected: a small count at the top centre, like Homeworld's selection readout.
	if not main.selected.is_empty():
		var t := "%d selected" % main.selected.size()
		var w := font.get_string_size(t, HORIZONTAL_ALIGNMENT_LEFT, -1, 13).x
		_draw.draw_string(font, Vector2((_draw.size.x - w) * 0.5, 84), t, HORIZONTAL_ALIGNMENT_LEFT, -1, 13, Color(0.8, 0.9, 1.0))
