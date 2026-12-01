## Screen overlay: selection rectangle, move-order flash, stats and controls help.
## Never touches the sim; main.gd feeds it and listens to selection_finished.
class_name Hud
extends CanvasLayer

signal selection_finished(rect: Rect2, additive: bool)

const HELP := "Left click/drag: select (Shift adds)   Right click: move   Ctrl+S: stop   F: focus\n" \
	+ "Middle drag or Alt+left drag: orbit   Wheel: zoom   WASD: pan   Q/E: down/up\n" \
	+ "Space: pause   +/-: speed"

var _dragging := false
var _drag_from := Vector2.ZERO
var _drag_to := Vector2.ZERO
var _flash_world := Vector3.ZERO
var _flash_left := 0.0

@onready var _overlay: Control = $Overlay
@onready var _stats: Label = $Stats
@onready var _help: Label = $Help


func _ready() -> void:
	_overlay.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_overlay.draw.connect(_draw_overlay)
	_help.text = HELP


func begin_drag(pos: Vector2) -> void:
	if Input.is_key_pressed(KEY_ALT):
		return  # Alt+left is the camera orbit
	_dragging = true
	_drag_from = pos
	_drag_to = pos


func update_drag(pos: Vector2) -> void:
	if _dragging:
		_drag_to = pos
		_overlay.queue_redraw()


func end_drag(pos: Vector2) -> void:
	if not _dragging:
		return
	_dragging = false
	_drag_to = pos
	_overlay.queue_redraw()
	selection_finished.emit(Rect2(_drag_from, _drag_to - _drag_from), Input.is_key_pressed(KEY_SHIFT))


func flash_order(world_pos: Vector3) -> void:
	_flash_world = world_pos
	_flash_left = 0.6


func set_stats(s: Dictionary) -> void:
	var state := "PAUSED" if s.paused else "x%s" % s.speed
	_stats.text = "t %.1f s  tick %d  %s\nsim step %.2f ms\nships %d  selected %d\ndebris %d  awake %d  drawn %d" % [
		s.time, s.tick, state, s.step_ms, s.ships, s.selected, s.debris, s.awake, s.shown]


func _process(delta: float) -> void:
	if _flash_left > 0.0:
		_flash_left -= delta
		_overlay.queue_redraw()


func _draw_overlay() -> void:
	if _dragging and _drag_from.distance_to(_drag_to) > 4.0:
		var r := Rect2(_drag_from, _drag_to - _drag_from).abs()
		_overlay.draw_rect(r, Color(0.6, 0.9, 1.0, 0.08), true)
		_overlay.draw_rect(r, Color(0.6, 0.9, 1.0, 0.8), false, 1.0)
	if _flash_left > 0.0:
		var cam := get_viewport().get_camera_3d()
		if cam and not cam.is_position_behind(_flash_world):
			var p := cam.unproject_position(_flash_world)
			var t := 1.0 - _flash_left / 0.6
			_overlay.draw_arc(p, 8.0 + 24.0 * t, 0.0, TAU, 32, Color(0.5, 1.0, 0.6, 1.0 - t), 2.0)
