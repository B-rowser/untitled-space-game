## RTS camera: orbits a focus point. Middle-drag (or Alt+left-drag) orbits, wheel zooms,
## WASD pans on the horizontal plane, Q/E moves the focus down/up.
class_name CameraRig
extends Node3D

@export var min_distance := 30.0
@export var max_distance := 2.5e6   # m: the whole 2000 km map fits
@export var pan_speed := 1.2       # fraction of distance per second
@export var orbit_speed := 0.006   # radians per pixel

var focus := Vector3.ZERO
var distance := 3000.0
var yaw := 0.0
var pitch := -0.6

signal manual_pan                 # WASD/QE moved the focus (stops camera follow)

var _target_focus := Vector3.ZERO
var _target_distance := 3000.0
var _orbiting := false

@onready var camera: Camera3D = $Camera3D


func _ready() -> void:
	_set_clip()
	camera.fov = 55.0
	_apply()


# Near and far planes follow the zoom so close-ups stay sharp and the whole map fits zoomed out.
func _set_clip() -> void:
	camera.near = clampf(distance * 0.001, 0.5, 5000.0)
	camera.far = clampf(distance * 8.0, 200000.0, 3.0e7)


## The view's origin moved by `d` (floating origin): keep looking at the same place.
func shift_origin(d: Vector3) -> void:
	focus += d
	_target_focus += d
	_apply()


func focus_on(pos: Vector3, dist: float) -> void:
	_target_focus = pos
	_target_distance = clampf(dist, min_distance, max_distance)


## Move the focus without changing the zoom (camera follow).
func set_focus_target(pos: Vector3) -> void:
	_target_focus = pos


func _process(delta: float) -> void:
	var move := Vector3.ZERO
	if not Input.is_key_pressed(KEY_CTRL) and not _typing():
		if Input.is_key_pressed(KEY_W): move.z -= 1.0
		if Input.is_key_pressed(KEY_S): move.z += 1.0
		if Input.is_key_pressed(KEY_A): move.x -= 1.0
		if Input.is_key_pressed(KEY_D): move.x += 1.0
		if Input.is_key_pressed(KEY_Q): move.y -= 1.0
		if Input.is_key_pressed(KEY_E): move.y += 1.0
	if move != Vector3.ZERO:
		var flat := Basis(Vector3.UP, yaw)
		_target_focus += flat * move.normalized() * distance * pan_speed * delta
		manual_pan.emit()
	var k := 1.0 - exp(-delta * 10.0)
	focus = focus.lerp(_target_focus, k)
	distance = exp(lerpf(log(distance), log(_target_distance), k))
	_apply()


## True while a text field (the script editor) has the keyboard: WASD are letters then.
func _typing() -> bool:
	var f := get_viewport().gui_get_focus_owner()
	return f is TextEdit or f is LineEdit


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventMouseButton:
		var orbit_button: bool = event.button_index == MOUSE_BUTTON_MIDDLE \
			or (event.button_index == MOUSE_BUTTON_LEFT and event.alt_pressed)
		if orbit_button:
			_orbiting = event.pressed
		elif event.pressed and event.button_index == MOUSE_BUTTON_WHEEL_UP:
			_target_distance = clampf(_target_distance * 0.85, min_distance, max_distance)
		elif event.pressed and event.button_index == MOUSE_BUTTON_WHEEL_DOWN:
			_target_distance = clampf(_target_distance / 0.85, min_distance, max_distance)
	elif event is InputEventMouseMotion and _orbiting:
		yaw -= event.relative.x * orbit_speed
		pitch = clampf(pitch - event.relative.y * orbit_speed, -1.5, 1.5)


func _apply() -> void:
	_set_clip()
	var b := Basis(Vector3.UP, yaw) * Basis(Vector3.RIGHT, pitch)
	global_transform = Transform3D(b, focus)
	camera.transform = Transform3D(Basis(), Vector3(0, 0, distance))
