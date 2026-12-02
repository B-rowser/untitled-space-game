## Screen overlay: selection rectangle, move-order flash, clock line and controls help.
## Never touches the sim; main.gd feeds it and listens to selection_finished.
##
## Kept calm on purpose: by default only a one-line clock shows. F3 opens the sim counters
## (debug), F1 opens the controls.
class_name Hud
extends CanvasLayer

signal selection_finished(rect: Rect2, additive: bool)
signal speed_chosen(scale: float)   # a time button: 0 toggles pause, else the time scale

const SPEEDS := [0.0, 0.05, 0.25, 1.0, 2.0, 4.0, 8.0]   # time buttons by the clock (0: pause)

const HELP_HINT := "F1 controls   F3 debug"
const HELP := "Left click/drag: select (Shift adds; a box takes warships only)   Right click: the obvious order (enemy: attack, derelict or damaged friend: repair/recrew, friend: move to it, empty space: move disc)   Ctrl+right click: queue it instead\n" \
	+ "Move disc: Shift sets height, click goes, Esc/right click cancels; shows distance, ETA and rocks in the way   Alt+right click a ship: its menu   Ctrl+click enemy: attack   R: ram enemy under cursor\n" \
	+ "M: all warships   Home: mothership (twice: centre)   I: idle harvesters   X: keep the damaged   Z: same class   .: go to the latest event (again: older)   F5/F6/F7: stance aggressive/neutral/evasive\n" \
	+ "H: hold fire   C: run cold   Shift+C: EMCON level   O: hide behind a rock   J: harvest (Shift gas, Ctrl metal)   B: ferry to a depot   N: unload   Select the mothership or a cruiser: build panel (bottom left)   Ctrl+S: stop   Ctrl+1..9: set group, 1..9: select (twice: focus)   F: follow selection   Double click: follow ship   F2: unit scripts\n" \
	+ "Middle drag or Alt+left drag: orbit   Wheel: zoom (out to the whole map)   WASD: pan   Q/E: down/up\n" \
	+ "Space: sensors view (ship clusters as blobs; click one to select)   P: pause   Shift+P: nearly paused (x0.05)   +/-: speed   Tab: overlay level (calm / tags and motion / sensors)   V: sensors on or off   Backspace: hide the HUD   U: uplink lines   G: god view   T: test shot (Shift+T heavy)\n" \
	+ "F1: these controls   F3: debug counters"

var _dragging := false
var _drag_from := Vector2.ZERO
var _drag_to := Vector2.ZERO
var _flash_world := Vector3.ZERO
var _flash_left := 0.0
var _flash_color := Color(0.5, 1.0, 0.6)

# Order feedback colour by order type (Homeworld-style: you can tell what you ordered at a glance).
const ORDER_COLORS := {
	"move": Color(0.5, 1.0, 0.6), "attack": Color(1.0, 0.4, 0.3), "ram": Color(1.0, 0.7, 0.2),
	"repair": Color(0.45, 0.8, 1.0), "test": Color(0.9, 0.9, 0.9),
}
var _report_left := 0.0
var show_debug := false          # F3: sim counters
var show_help := false           # F1: the controls
var _last_stats := {}
var _speed_box := HBoxContainer.new()
var _speed_buttons: Array[Button] = []
var _god := Label.new()
var _idle := Button.new()          # "2 idle harvesters": click selects them (main.gd fills it)

@onready var _overlay: Control = $Overlay
@onready var _stats: Label = $Stats
@onready var _help: Label = $Help
@onready var _ship: RichTextLabel = $ShipPanel
@onready var _report: Label = $Report


func _ready() -> void:
	_overlay.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_overlay.draw.connect(_draw_overlay)
	_help.add_theme_font_size_override("font_size", 13)
	var box := StyleBoxFlat.new()
	box.bg_color = Color(0.02, 0.04, 0.08, 0.88)
	box.set_content_margin_all(14)
	box.border_color = Color(0.4, 0.6, 0.9, 0.3)
	box.set_border_width_all(1)
	_help_style = box
	_apply_help()
	_build_speed_buttons()


## Small time buttons right of the clock: pause, nearly paused (x0.05), slow, normal, fast.
func _build_speed_buttons() -> void:
	_speed_box.position = Vector2(84, 6)
	_speed_box.add_theme_constant_override("separation", 2)
	add_child(_speed_box)
	for sp in SPEEDS:
		var b := Button.new()
		b.text = "||" if sp == 0.0 else ("x%s" % str(sp).trim_suffix(".0"))
		b.tooltip_text = "Pause (P)" if sp == 0.0 else ("Nearly paused: x0.05 (Shift+P)" if sp == 0.05 else "Time x%s (+/- step)" % str(sp).trim_suffix(".0"))
		b.focus_mode = Control.FOCUS_NONE
		b.flat = true
		b.add_theme_font_size_override("font_size", 12)
		b.custom_minimum_size = Vector2(30, 22)
		var scale: float = sp
		b.pressed.connect(func(): speed_chosen.emit(scale))
		_speed_box.add_child(b)
		_speed_buttons.append(b)
	_idle.flat = true
	_idle.focus_mode = Control.FOCUS_NONE
	_idle.visible = false
	_idle.add_theme_font_size_override("font_size", 12)
	_idle.add_theme_color_override("font_color", Color(1.0, 0.8, 0.35))
	_idle.tooltip_text = "Select the idle harvesters (I)"
	_speed_box.add_child(_idle)
	_god.text = "  GOD VIEW"
	_god.visible = false
	_god.add_theme_font_size_override("font_size", 12)
	_speed_box.add_child(_god)


## The idle-harvester notice by the clock: hidden at 0.
func set_idle_harvesters(n: int, on_click: Callable) -> void:
	_idle.visible = n > 0
	_idle.text = "  %d idle harvester%s" % [n, "" if n == 1 else "s"]
	if not _idle.pressed.is_connected(on_click):
		_idle.pressed.connect(on_click)


func _light_speed(paused: bool, speed: float) -> void:
	for k in SPEEDS.size():
		var on: bool = paused if SPEEDS[k] == 0.0 else (not paused and is_equal_approx(SPEEDS[k], speed))
		_speed_buttons[k].modulate = Color(1, 1, 1, 1) if on else Color(0.6, 0.65, 0.75, 0.55)


var _help_style: StyleBoxFlat


func toggle_help() -> void:
	show_help = not show_help
	_apply_help()


func toggle_debug() -> void:
	show_debug = not show_debug
	if not _last_stats.is_empty():
		set_stats(_last_stats)


## F1 shows the controls as a panel in the middle of the screen; otherwise a one-line hint.
func _apply_help() -> void:
	if show_help:
		_help.text = HELP
		_help.set_anchors_preset(Control.PRESET_CENTER)
		_help.grow_horizontal = Control.GROW_DIRECTION_BOTH
		_help.grow_vertical = Control.GROW_DIRECTION_BOTH
		_help.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
		_help.custom_minimum_size = Vector2(minf(1100.0, get_viewport().get_visible_rect().size.x - 80.0), 0)
		_help.add_theme_stylebox_override("normal", _help_style)
		_help.add_theme_color_override("font_color", Color(0.8, 0.87, 1.0))
		_help.reset_size()
		_help.position = (get_viewport().get_visible_rect().size - _help.size) * 0.5
	else:
		_help.text = HELP_HINT
		_help.autowrap_mode = TextServer.AUTOWRAP_OFF
		_help.custom_minimum_size = Vector2.ZERO
		_help.remove_theme_stylebox_override("normal")
		_help.add_theme_color_override("font_color", Color(0.45, 0.5, 0.6))
		_help.set_anchors_preset(Control.PRESET_BOTTOM_LEFT)
		_help.offset_left = 12.0
		_help.offset_right = 300.0
		_help.offset_top = -30.0
		_help.offset_bottom = -10.0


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


func flash_order(world_pos: Vector3, kind := "move") -> void:
	_flash_world = world_pos
	_flash_color = ORDER_COLORS.get(kind, ORDER_COLORS.move)
	_flash_left = 0.9


func set_stats(s: Dictionary) -> void:
	_last_stats = s
	var state := ("PAUSED" if s.paused else "x%s" % s.speed) + ("  GOD VIEW" if s.god_view else "")
	_light_speed(s.paused, s.speed)
	_speed_box.visible = not show_debug
	if not show_debug:
		var secs := int(s.time)
		# The time buttons beside it show the speed; only god view needs saying.
		_stats.text = "%d:%02d" % [secs / 60, secs % 60]
		_god.visible = s.god_view
		_stats.position = Vector2(12, 10)
		return
	_stats.position = Vector2(272, 10)  # right of the fleet list
	var t: Dictionary = s.totals
	_stats.text = "t %.1f s  tick %d  %s\nsim step %.2f ms\nships %d (hot %d  warm %d  cold %d)  selected %d  destroyed %d\ndebris %d  awake %d  drawn %d\nrounds fired %d  in flight %d  hits %d  penetrating %d\ncollisions %d  rams %d\nderelicts %d  broken up %d  crew lost %d\nrevived %d  captured %d  recycled %d" % [
		s.time, s.tick, state, s.step_ms, s.ships, t.get("hot", 0), t.get("warm", 0), t.get("cold", 0), s.selected, t.destroyed, s.debris, s.awake, s.shown,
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
	t += _stealth_text(info)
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


const EMCON_NAMES := ["0: radar on, jammer allowed", "1: radar off", "2: receive only", "3: silent, off the uplink"]
const BAND_NAMES := {1: "eye", 2: "heat", 4: "radar", 8: "lidar", 16: "EM", 32: "grav"}


## Bands as words: "eye, heat".
static func band_names(bands: int) -> String:
	var w := []
	for b in BAND_NAMES:
		if bands & b:
			w.append(BAND_NAMES[b])
	return ", ".join(w)


## Stealth (docs/sensors.md): emission control, jamming, heat, how far the enemy would pick this
## ship up on each band (loudest first), and whether the enemy has it now.
func _stealth_text(info: Dictionary) -> String:
	var t := "EMCON %s%s\n" % [EMCON_NAMES[clampi(info.emcon, 0, 3)], "   [color=#ffcc33]JAMMING[/color]" if info.jamming else ""]
	t += "heat %.0f MW%s\n" % [info.heat / 1e6, "   RUNNING COLD" if info.cold else ""]
	var sig := [["radar", info.sig_radar], ["eye", info.sig_visual], ["heat", info.sig_thermal], ["EM", info.sig_em], ["grav", info.sig_grav]]
	sig = sig.filter(func(x): return x[1] >= 1.0)
	sig.sort_custom(func(a, b): return a[1] > b[1])
	var parts := []
	for x in sig:
		parts.append("%s %s" % [x[0], "map-wide" if x[1] >= 2.0e6 else "%.0f km" % (x[1] / 1000.0)])
	t += "[color=#9aa6bb]enemy picks it up at: %s[/color]\n" % "  ".join(parts)
	var spotted: int = info.get("spotted", 0)
	if spotted != 0:
		t += "[color=#ff6a4d]SPOTTED by the enemy (%s)[/color]\n" % band_names(spotted)
	else:
		t += "[color=#66dd88]not seen by the enemy[/color]\n"
	return t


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
			# Two expanding rings, the second a beat behind: a pulse that says where, then fades.
			var t := 1.0 - _flash_left / 0.9
			for k in 2:
				var u := clampf(t * 1.4 - k * 0.4, 0.0, 1.0)
				if u > 0.0 and u < 1.0:
					_overlay.draw_arc(p, 6.0 + 26.0 * u, 0.0, TAU, 40, Color(_flash_color, (1.0 - u) * 0.9), 2.0)
			_overlay.draw_circle(p, 3.0, Color(_flash_color, 1.0 - t))
