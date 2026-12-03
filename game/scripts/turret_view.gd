## Draws every gun mount on the hulls in view: a housing that yaws round its mount and barrels that
## pitch, pointing where the sim has the gun trained (docs/ship-designs.md). Greybox boxes.
## Reads the sim only.
class_name TurretView
extends Node3D

const MAX_MOUNTS := 4096
const SHOW_LENGTHS := 60.0       # hide mounts on ships farther from the camera than this many hull lengths
const NO_BARREL := ["missile", "em"]

var main: Node                   # main.gd
var mounts_shown := 0
var _mounts := []                # per class: [{at, facing, half, barrel}] in gun-module order
var _housing: MultiMeshInstance3D
var _barrel: MultiMeshInstance3D


func build() -> void:
	for c in main.classes:
		var list := []
		for m in c.modules:
			if m.type != "gun":
				continue
			var f: Vector3 = m.facing
			# Mounts on the bow or fixed forward still sit on the deck they are nearest to.
			var up := f
			if absf(f.z) > 0.6:
				up = Vector3(0, 1 if m.at.y >= 0.0 else -1, 0) if absf(m.at.y) >= absf(m.at.x) else Vector3(signf(m.at.x), 0, 0)
			list.append({"at": _surface(c.hull_boxes, m.at, up), "up": up, "half": m.half, "barrel": not (m.kind in NO_BARREL)})
		_mounts.append(list)
	var housing := BoxMesh.new()
	_housing = _layer(housing)
	var barrel := BoxMesh.new()   # unit box from z 0 to 1: origin at the trunnion
	var st := SurfaceTool.new()
	st.append_from(barrel, 0, Transform3D(Basis(), Vector3(0, 0, 0.5)))
	_barrel = _layer(st.commit())


## Move a mount out along `up` until it is clear of every hull box it sits in, so it shows.
func _surface(boxes: PackedFloat32Array, at: Vector3, up: Vector3) -> Vector3:
	var p := at
	for pass_no in 3:
		for b in boxes.size() / 6:
			var half := Vector3(boxes[b * 6], boxes[b * 6 + 1], boxes[b * 6 + 2])
			var d := p - Vector3(boxes[b * 6 + 3], boxes[b * 6 + 4], boxes[b * 6 + 5])
			if absf(d.x) < half.x and absf(d.y) < half.y and absf(d.z) < half.z:
				var out := INF
				for k in 3:
					if absf(up[k]) > 0.01:
						out = minf(out, (half[k] - d[k] * signf(up[k])) / absf(up[k]))
				p += up * (out + 0.001)
	return p


func _layer(mesh: Mesh) -> MultiMeshInstance3D:
	var mm := MultiMesh.new()
	mm.transform_format = MultiMesh.TRANSFORM_3D
	mm.use_colors = true
	mm.mesh = mesh
	mm.instance_count = MAX_MOUNTS
	mm.visible_instance_count = 0
	var mat := StandardMaterial3D.new()
	mat.vertex_color_use_as_albedo = true
	mat.metallic = 0.3
	mat.roughness = 0.6
	var mmi := MultiMeshInstance3D.new()
	mmi.multimesh = mm
	mmi.material_override = mat
	mmi.custom_aabb = main.BIG_AABB
	add_child(mmi)
	return mmi


func _process(_delta: float) -> void:
	if _housing == null or main.ship_drawn.size() != main.ship_classes.size():
		return
	var dirs: PackedFloat32Array = main.sim.get_gun_dirs()
	var alpha := clampf(main.accumulator / main.tick_seconds, 0.0, 1.0)
	var cam: Vector3 = main.rig.camera.global_position
	var at := 0   # index into dirs
	var n := 0
	var nb := 0
	for i in main.ship_classes.size():
		var cls: int = main.ship_classes[i]
		var list: Array = _mounts[cls]
		var first := at
		at += list.size() * 3
		if main.ship_drawn[i] == 0 or at > dirs.size() or n + list.size() > MAX_MOUNTS:
			continue
		var p: Vector3 = main._ship_position(main.prev_xf, i).lerp(main._ship_position(main.curr_xf, i), alpha)
		if cam.distance_to(p) > SHOW_LENGTHS * main.classes[cls].length:
			continue
		var q: Quaternion = main._ship_rotation(main.prev_xf, i).slerp(main._ship_rotation(main.curr_xf, i), alpha)
		var hull := Transform3D(Basis(q), p)
		var col: Color = main.SIDE_COLORS[main.ship_sides[i]].darkened(0.62)
		for k in list.size():
			var m: Dictionary = list[k]
			var up: Vector3 = m.up
			var half: Vector3 = m.half
			var dir := Vector3(dirs[first + k * 3], dirs[first + k * 3 + 1], dirs[first + k * 3 + 2])
			# Yaw: the gun's direction laid flat on the deck. Straight up keeps the bow's way.
			var flat := dir - up * dir.dot(up)
			if flat.length() < 0.05:
				flat = Vector3(0, 0, 1) - up * up.z
			flat = flat.normalized()
			var size := Vector3(maxf(half.x, half.y) * 2.2, minf(half.x, half.y) * 3.0, half.z * 2.1)
			var yaw := Basis(up.cross(flat), up, flat)
			var centre: Vector3 = m.at + up * size.y * 0.5
			_housing.multimesh.set_instance_transform(n, hull * Transform3D(yaw * Basis.from_scale(size), centre))
			_housing.multimesh.set_instance_color(n, col)
			n += 1
			if m.barrel:
				# Pitch: the barrels point exactly where the gun does.
				var side := up.cross(dir)
				side = side.normalized() if side.length() > 0.05 else up.cross(flat)
				var aim := Basis(side, dir.cross(side), dir)
				var thick := size.y * 0.35
				_barrel.multimesh.set_instance_transform(nb, hull * Transform3D(aim * Basis.from_scale(Vector3(thick * 1.8, thick, half.z * 3.6)), centre + up * size.y * 0.1))
				_barrel.multimesh.set_instance_color(nb, col.lightened(0.3))
				nb += 1
	_housing.multimesh.visible_instance_count = n
	_barrel.multimesh.visible_instance_count = nb
	mounts_shown = n


## World-space (view) direction of gun `k` (in gun order) of ship `i`, for tests.
func gun_direction(i: int, k: int) -> Vector3:
	var dirs: PackedFloat32Array = main.sim.get_gun_dirs()
	var at := 0
	for j in i:
		at += _mounts[main.ship_classes[j]].size() * 3
	var d := Vector3(dirs[at + k * 3], dirs[at + k * 3 + 1], dirs[at + k * 3 + 2])
	return main._ship_rotation(main.curr_xf, i) * d
