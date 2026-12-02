## Screen overlay: selection rectangle, move-order flash, stats and controls help.
## Never touches the sim; main.gd feeds it and listens to selection_finished.
class_name Hud
extends CanvasLayer

signal selection_finished(rect: Rect2, additive: bool)

const HELP := "Left click/drag: select (Shift adds)   Right click: move disc (Shift: height, click: go, Esc/right: cancel)   Ctrl+click enemy: attack   R: ram enemy under cursor\n" \
	+ "H: hold fire   C: run cold   O: hide behind a rock   J: harvest (Shift gas, Ctrl metal)   B: ferry to a depot   N: unload   Ctrl+S: stop   Ctrl+1..9: set group, 1..9: select (twice: focus)   F: follow selection   Right click a ship: centre/zoom/follow menu   Double click: follow ship   F2: unit scripts\n" \
	+ "Middle drag or Alt+left drag: orbit   Wheel: zoom (out to the whole map)   WASD: pan   Q/E: down/up\n" \
	+ "Space: pause   +/-: speed   U: uplink lines   V: sensor coverage   G: god view (show undetected enemies)   T: test shot (Shift+T heavy)"

var _dragging := false
var _drag_from := Vector2.ZERO
var _drag_to := Vector2.ZERO
var _flash_world := Vector3.ZERO
var _flash_left := 0.0
var _report_left := 0.0

@onready var _overlay: Control = $Overlay
@onready var _stats: Label = $Stats
@onready var _help: Label = $Help
@onready var _ship: RichTextLabel = $ShipPanel
@onready var _report: Label = $Report


func _ready() -> void:
	_overlay.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_overlay.draw.connect(_draw_overlay)
	_help.text = HELP
	_help.add_theme_font_size_override("font_size", 12)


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
	var state := ("PAUSED" if s.paused else "x%s" % s.speed) + ("  GOD VIEW" if s.god_view else "  fog of war")
	var t: Dictionary = s.totals
	_stats.text = "t %.1f s  tick %d  %s\nsim step %.2f ms\nships %d  selected %d  destroyed %d\ndebris %d  awake %d  drawn %d\nrounds fired %d  in flight %d  hits %d  penetrating %d\ncollisions %d  rams %d\nderelicts %d  broken up %d  crew lost %d\nrevived %d  captured %d  recycled %d" % [
		s.time, s.tick, state, s.step_ms, s.ships, s.selected, t.destroyed, s.debris, s.awake, s.shown,
		t.rounds, s.rounds, t.hits, t.penetrations, t.impacts, t.rams,
		t.get("derelicts", 0), t.get("broken_up", 0), t.get("crew_lost", 0), t.get("revived", 0), t.get("captured", 0), t.get("recycled", 0)]


func show_report(text: String) -> void:
	_report.text = text
	_report.modulate.a = 1.0
	_report_left = 6.0


const STATE_NAMES := ["ok", "degraded", "destroyed", "unpowered"]
const STATE_COLORS := ["#4dff73", "#ffcc33", "#ff4033", "#8c8c99"]


func show_ship(info: Dictionary) -> void:
	_ship.visible = not info.is_empty()
	if info.is_empty():
		return
	var d: Dictionary = info.design
	var t := "[b]%s %d[/b]  %s, %d m, %.0f t\n" % [d.name, info.index, d.role, d.length, d.mass / 1000.0]
	if info.get("broken", false):
		t += "[color=#ff4033]BROKEN UP (debris)[/color]\n"
	elif info.get("derelict", false):
		t += "[color=#ff4033]DERELICT: disabled, drifting, salvageable[/color]\n"
	elif info.destroyed:
		t += "[color=#ff4033]DESTROYED (wreck)[/color]\n"
	if info.get("crew_max", 0) > 0:
		t += "%s %d / %d\n" % ["survivors" if info.get("derelict", false) else "crew", info.crew, info.crew_max]
	if info.get("berths", 0) > 0:
		t += "crew reserve %d / %d\n" % [info.reserve, info.berths]
	var job: int = info.get("job", 0)
	if job > 0:
		t += "[color=#66ccff]%s ship %d%s[/color]\n" % [["", "REPAIRING", "RECREWING", "RESCUING FROM", "TOWING", "REFURBISHING", "RECYCLING"][job], info.job_target, "  (in tow)" if info.get("towing", -1) >= 0 else ""]
	if info.get("yard_work", 0) > 0:
		t += "[color=#66ccff]%s AT YARD (ship %d)[/color]\n" % [["", "REFIT", "RECYCLING"][info.yard_work], info.yard]
	t += "structure %.0f / %.0f\n" % [info.structure, info.structure_max]
	t += "power %.1f / %.1f MW\n" % [info.power_output / 1e6, info.power_draw / 1e6]
	t += "accel %.2f m/s² (design %.2f)   turn %d%%\n" % [info.accel, d.accel, roundi(info.turn_share * 100.0)]
	t += "sensor %.1f km   guns %d\n" % [info.sensor_range / 1000.0, info.guns_ready]
	if info.get("shield_max", 0.0) > 0.0:
		t += "[color=#66aaff]shield %.0f / %.0f[/color]\n" % [info.shield, info.shield_max]
	var ammo := ""
	for f in ["energy", "kinetic", "missile"]:
		var cap: float = info.get("arsenal_" + f, -1.0)
		if cap > 0.0:
			ammo += "%s %.0f/%.0f  " % [f, info["ammo_" + f], cap]
	if ammo != "":
		t += "ammo %s%s\n" % [ammo, "(in combat)" if info.get("in_combat", false) else "(restocking)"]
	if info.get("nukes", 0) > 0:
		t += "[color=#ffffff]NUKES LOADED %d[/color]\n" % info.nukes
	if not info.get("life_support", true):
		t += "[color=#ff4033]LIFE SUPPORT DOWN: keeps its routine, takes no orders[/color]\n"
	if info.get("evading", false):
		t += "[color=#ffcc33]EVADING[/color]\n"
	if info.get("target_module", "") != "":
		t += "railguns and lasers aim at: %s\n" % info.target_module
	var link := "MOTHERSHIP" if info.mothership else ("linked" if info.linked else "[color=#ff4033]NO UPLINK: runs its script, takes no orders[/color]")
	t += "uplink %s%s\n" % [link, "  (range %.0f km)" % (info.uplink_range / 1000.0) if info.uplink_range > 0 else "  (via a nearby ship)"]
	t += "heat %.0f MW%s\n" % [info.heat / 1e6, "   RUNNING COLD" if info.cold else ""]
	if info.cruise == 1:
		t += "[color=#ffcc33]CRUISE DRIVE SPOOLING (guns off)[/color]\n"
	elif info.cruise == 2:
		t += "[color=#ffcc33]CRUISING %.1f km/s[/color]\n" % (info.cruise_speed_now / 1000.0)
	if info.hold_fire:
		t += "[color=#ffcc33]HOLDING FIRE[/color]\n"
	if info.attack_target >= 0:
		t += "[color=#ff8866]ATTACKING ship %d[/color]\n" % info.attack_target
	if info.hold_capacity > 0:
		t += "hold gas %d t  metal %d t  of %d t   (mass %.0f t)\n" % [info.cargo_gas, info.cargo_metal, info.hold_capacity, info.mass_now / 1000.0]
	if info.depot_capacity > 0:
		t += "depot gas %d t  metal %d t  (max %d t each)\n" % [info.pool_gas, info.pool_metal, info.depot_capacity]
	if info.task > 0:
		var what: String = ["", "HARVESTING", "FERRYING", "UNLOADING"][info.task]
		if info.task == 1:
			if info.task_returning:
				what += " (returning to depot %d)" % info.task_dock
			elif info.task_source >= 0:
				what += " from %s" % ["a nebula", "an asteroid", "a wreck"][info.task_source]
		elif info.task_dock >= 0:
			what += " (depot %d)" % info.task_dock
		t += "[color=#88ddff]%s[/color]\n" % what
	t += "script %s%s\n" % [info.script if info.script != "" else "none", "   [player order]" if info.player_order else ""]
	var arm: Dictionary = d.armour
	t += "armour bow %d  side %d  stern %d mm\n\n" % [arm.bow, arm.port, arm.stern]
	var mods: Array = d.modules
	for k in mods.size():
		var st: int = info.module_state[k]
		t += "[color=%s]%-18s %3d%%  %s[/color]\n" % [STATE_COLORS[st], mods[k].name, roundi(info.module_hp[k] * 100.0), STATE_NAMES[st]]
	_ship.text = t


func _process(delta: float) -> void:
	if _report_left > 0.0:
		_report_left -= delta
		_report.modulate.a = clampf(_report_left, 0.0, 1.0)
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
