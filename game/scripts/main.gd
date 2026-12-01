## Runs the C++ battle at a fixed 30 Hz and draws it with interpolation.
## Rules live in the sim core (SimBattle). This script only presents and forwards orders.
extends Node3D

const SIDE_COLORS := [Color("59d1ff"), Color("ff6a4d")]
const SELECTED_COLOR := Color("f4f7ff")
const MAX_STEPS_PER_FRAME := 4
const DEBRIS_MAX := 30000
const DEBRIS_REFRESH_TICKS := 3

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

@onready var rig: CameraRig = $CameraRig
@onready var hud: Hud = $Hud


func _ready() -> void:
	sim = SimBattle.new()
	sim.start({"workers": 4, "seed": 42, "ships_per_side": 40, "debris_pieces": 200000})
	tick_seconds = sim.get_tick_seconds()
	classes = sim.get_classes()
	ship_classes = sim.get_ship_classes()
	ship_sides = sim.get_ship_sides()
	curr_xf = sim.get_ship_transforms(Vector3.ZERO)
	prev_xf = curr_xf
	_build_environment()
	_build_ship_meshes()
	_build_markers()
	_build_debris()
	hud.selection_finished.connect(_on_selection_rect)
	rig.focus_on(Vector3(0, 0, -3500), 4200.0)


func _process(delta: float) -> void:
	if not paused:
		accumulator += delta * time_scale
		var steps := 0
		while accumulator >= tick_seconds and steps < MAX_STEPS_PER_FRAME:
			prev_xf = curr_xf
			sim.step()
			curr_xf = sim.get_ship_transforms(Vector3.ZERO)
			accumulator -= tick_seconds
			steps += 1
			if sim.get_tick() % DEBRIS_REFRESH_TICKS == 0:
				_refresh_debris()
		if steps == MAX_STEPS_PER_FRAME:
			accumulator = 0.0  # we are behind; drop time rather than spiral
	_draw_ships(clampf(accumulator / tick_seconds, 0.0, 1.0))
	hud.set_stats({
		"tick": sim.get_tick(), "time": sim.get_time(), "step_ms": sim.get_last_step_ms(),
		"ships": sim.get_ship_count(), "selected": selected.size(),
		"debris": sim.get_debris_total(), "awake": sim.get_debris_awake(),
		"shown": debris_mm.multimesh.visible_instance_count, "paused": paused, "speed": time_scale,
	})


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventKey and event.pressed and not event.echo:
		match event.keycode:
			KEY_SPACE: paused = not paused
			KEY_EQUAL, KEY_KP_ADD: time_scale = minf(time_scale * 2.0, 8.0)
			KEY_MINUS, KEY_KP_SUBTRACT: time_scale = maxf(time_scale * 0.5, 0.25)
			KEY_F: _focus_selection()
			KEY_S when event.ctrl_pressed: _stop_selection()
	elif event is InputEventMouseButton and event.pressed:
		if event.button_index == MOUSE_BUTTON_LEFT:
			hud.begin_drag(event.position)
		elif event.button_index == MOUSE_BUTTON_RIGHT and not selected.is_empty():
			_order_move(event.position)
	elif event is InputEventMouseButton and not event.pressed and event.button_index == MOUSE_BUTTON_LEFT:
		hud.end_drag(event.position)
	elif event is InputEventMouseMotion:
		hud.update_drag(event.position)


# --- drawing -----------------------------------------------------------------------------

func _ship_position(xf: PackedFloat32Array, i: int) -> Vector3:
	return Vector3(xf[i * 7], xf[i * 7 + 1], xf[i * 7 + 2])


func _ship_rotation(xf: PackedFloat32Array, i: int) -> Quaternion:
	return Quaternion(xf[i * 7 + 3], xf[i * 7 + 4], xf[i * 7 + 5], xf[i * 7 + 6])


func _draw_ships(alpha: float) -> void:
	var n := ship_classes.size()
	for i in n:
		var p := _ship_position(prev_xf, i).lerp(_ship_position(curr_xf, i), alpha)
		var q := _ship_rotation(prev_xf, i).slerp(_ship_rotation(curr_xf, i), alpha)
		var xf := Transform3D(Basis(q), p)
		class_meshes[ship_classes[i]].multimesh.set_instance_transform(ship_slot[i], xf)
		markers.multimesh.set_instance_transform(i, Transform3D(Basis(), p))
		markers.multimesh.set_instance_color(i, SELECTED_COLOR if selected.has(i) else SIDE_COLORS[ship_sides[i]])


func _refresh_debris() -> void:
	var half := clampf(rig.distance * 0.8, 600.0, 5000.0)
	var d: PackedFloat32Array = sim.get_debris_near(rig.focus, half, DEBRIS_MAX, Vector3.ZERO)
	var n := d.size() / 4
	var mm := debris_mm.multimesh
	for i in n:
		var r := d[i * 4 + 3]
		mm.set_instance_transform(i, Transform3D(Basis().scaled(Vector3(r, r, r)), Vector3(d[i * 4], d[i * 4 + 1], d[i * 4 + 2])))
	mm.visible_instance_count = n


# --- orders and selection ----------------------------------------------------------------

func _screen_pos(i: int) -> Variant:
	var p := _ship_position(curr_xf, i)
	if rig.camera.is_position_behind(p):
		return null
	return rig.camera.unproject_position(p)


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
	for i in ship_sides.size():
		if ship_sides[i] != 0:
			continue
		var s = _screen_pos(i)
		if s != null and rect.abs().has_point(s):
			selected[i] = true


func _selection_centroid() -> Vector3:
	var c := Vector3.ZERO
	for i in selected:
		c += _ship_position(curr_xf, i)
	return c / maxf(1.0, selected.size())


func _order_move(screen: Vector2) -> void:
	# Move on the horizontal plane through the selection, keeping the group's shape.
	var c := _selection_centroid()
	var from := rig.camera.project_ray_origin(screen)
	var dir := rig.camera.project_ray_normal(screen)
	var hit = Plane(Vector3.UP, c.y).intersects_ray(from, dir)
	if hit == null:
		return
	for i in selected:
		var offset := (_ship_position(curr_xf, i) - c).limit_length(1500.0)
		sim.order_move(i, (hit as Vector3) + offset, Vector3.ZERO)
	hud.flash_order(hit)


func _stop_selection() -> void:
	for i in selected:
		sim.order_stop(i)


func _focus_selection() -> void:
	if not selected.is_empty():
		rig.focus_on(_selection_centroid(), rig.distance)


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
		pts.append(Vector3(s * cos(t), u, s * sin(t)) * 90000.0)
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
	var stars := MeshInstance3D.new()
	stars.mesh = mesh
	stars.material_override = mat
	stars.custom_aabb = AABB(Vector3(-1e5, -1e5, -1e5), Vector3(2e5, 2e5, 2e5))
	add_child(stars)


func _hull_mesh(L: float) -> ArrayMesh:
	# Same five boxes as the sim's placeholder hull (sim/src/battle.cpp HullParts).
	var parts := [
		[Vector3(.12, .08, .40), Vector3(0, 0, 0)], [Vector3(.15, .10, .06), Vector3(0, 0, -.44)],
		[Vector3(.04, .05, .08), Vector3(0, .13, .05)], [Vector3(.03, .03, .20), Vector3(.17, 0, 0)],
		[Vector3(.03, .03, .20), Vector3(-.17, 0, 0)],
	]
	var st := SurfaceTool.new()
	for p in parts:
		var box := BoxMesh.new()
		box.size = p[0] * 2.0 * L
		st.append_from(box, 0, Transform3D(Basis(), p[1] * L))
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
		mm.mesh = _hull_mesh(classes[c].length)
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
	markers.custom_aabb = AABB(Vector3(-1e5, -1e5, -1e5), Vector3(2e5, 2e5, 2e5))
	add_child(markers)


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
	debris_mm.custom_aabb = AABB(Vector3(-1e5, -1e5, -1e5), Vector3(2e5, 2e5, 2e5))
	add_child(debris_mm)
	_refresh_debris()
