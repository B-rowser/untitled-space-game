## Draws the map: asteroids as grey rocks, nebulae as faint clouds, and the planned course of
## each selected ship (waypoints around the rocks). Greybox.
class_name MapView
extends Node3D

const ROCK_COLOR := Color(0.42, 0.40, 0.38)
const NEBULA_COLOR := Color(0.55, 0.35, 0.75, 0.10)
const PATH_COLOR := Color(1.0, 0.85, 0.35, 0.5)

var main: Node                        # main.gd
var _rocks: Node3D                    # in map coordinates; shifted by -world_origin
var _path_mesh := ImmediateMesh.new()


func build() -> void:
	_rocks = Node3D.new()
	add_child(_rocks)
	var a: PackedFloat32Array = main.sim.get_asteroids(Vector3.ZERO)
	var rock_mesh := SphereMesh.new()
	rock_mesh.radius = 1.0
	rock_mesh.height = 2.0
	rock_mesh.radial_segments = 16
	rock_mesh.rings = 8
	var rock_mat := StandardMaterial3D.new()
	rock_mat.albedo_color = ROCK_COLOR
	rock_mat.roughness = 1.0
	var mm := MultiMesh.new()
	mm.transform_format = MultiMesh.TRANSFORM_3D
	mm.mesh = rock_mesh
	mm.instance_count = a.size() / 4
	for k in mm.instance_count:
		var o := k * 4
		var r := a[o + 3]
		# Squash each rock a little, the same way every run, so they read as rocks.
		var sq := Vector3(1.0 + 0.25 * sin(k * 1.7), 0.8 + 0.2 * cos(k * 2.3), 1.0 + 0.2 * sin(k * 0.9))
		var basis := Basis(Vector3(sin(k * 0.7), 1.0, cos(k * 1.3)).normalized(), k * 0.61).scaled(sq * r)
		mm.set_instance_transform(k, Transform3D(basis, Vector3(a[o], a[o + 1], a[o + 2])))
	var mmi := MultiMeshInstance3D.new()
	mmi.multimesh = mm
	mmi.material_override = rock_mat
	mmi.custom_aabb = main.BIG_AABB
	_rocks.add_child(mmi)

	var n: PackedFloat32Array = main.sim.get_nebulae(Vector3.ZERO)
	for k in n.size() / 4:
		var o := k * 4
		var cloud := MeshInstance3D.new()
		var sphere := SphereMesh.new()
		sphere.radius = n[o + 3]
		sphere.height = n[o + 3] * 2.0
		cloud.mesh = sphere
		var mat := ShaderMaterial.new()
		mat.shader = _nebula_shader()
		cloud.material_override = mat
		cloud.position = Vector3(n[o], n[o + 1], n[o + 2])
		_rocks.add_child(cloud)

	var path_mat := StandardMaterial3D.new()
	path_mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	path_mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	path_mat.vertex_color_use_as_albedo = true
	path_mat.no_depth_test = true
	var pmi := MeshInstance3D.new()
	pmi.mesh = _path_mesh
	pmi.material_override = path_mat
	pmi.custom_aabb = main.BIG_AABB
	add_child(pmi)


# A nebula reads as a soft-edged volume: nearly clear face-on, denser toward its silhouette, so
# it no longer paints a flat purple disc over half the screen. Only the back faces are drawn,
# so the camera inside the cloud sees a faint tint and the rim, not a wall.
var _nebula := Shader.new()


func _nebula_shader() -> Shader:
	if _nebula.code == "":
		_nebula.code = """
shader_type spatial;
render_mode unshaded, cull_front, depth_draw_never, blend_mix;
uniform vec4 tint : source_color = vec4(%f, %f, %f, 1.0);
void fragment() {
	float facing = abs(dot(NORMAL, VIEW));
	ALBEDO = tint.rgb;
	ALPHA = 0.025 + 0.16 * pow(1.0 - facing, 3.0);
}
""" % [NEBULA_COLOR.r, NEBULA_COLOR.g, NEBULA_COLOR.b]
	return _nebula


func _process(_delta: float) -> void:
	if _rocks == null:
		return
	_rocks.position = -main.world_origin
	_path_mesh.clear_surfaces()
	var any := false
	for i in main.selected:
		var path: PackedVector3Array = main.sim.get_ship_path(i, main.world_origin)
		if path.is_empty():
			continue
		if not any:
			_path_mesh.surface_begin(Mesh.PRIMITIVE_LINES)
			any = true
		var at: Vector3 = main._ship_position(main.curr_xf, i)
		for w in path:
			_path_mesh.surface_set_color(PATH_COLOR)
			_path_mesh.surface_add_vertex(at)
			_path_mesh.surface_set_color(PATH_COLOR)
			_path_mesh.surface_add_vertex(w)
			at = w
	if any:
		_path_mesh.surface_end()
