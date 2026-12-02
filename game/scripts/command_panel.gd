## RTS layer of the HUD: command bar, fleet list, control groups, selection summary, event log,
## command status line and the victory / defeat banner. Greybox: plain panels and buttons.
##
## Reads the sim through main.gd and never changes it; buttons emit `command`, and main.gd turns
## that into orders exactly as it does for the keyboard.
class_name CommandPanel
extends CanvasLayer

signal command(name: String)                      # move, attack, ram, stop, hold, cold, scripts
signal select_class(cls: int, additive: bool)
signal select_group(group: int)

const COL_TEXT := Color(0.8, 0.87, 1.0)
const COL_DIM := Color(0.55, 0.62, 0.75)
const COL_GOOD := Color(0.45, 1.0, 0.6)
const COL_WARN := Color(1.0, 0.8, 0.3)
const COL_BAD := Color(1.0, 0.4, 0.3)
const LOG_LINES := 6
const LOG_TTL := 20.0                              # s (real time) an event stays before it fades
const LOG_TTL_BRIEFING := 90.0                     # scenario briefings stay longer
const LOG_FADE := 3.0
const REFRESH := 0.2                               # s between list / status refreshes

const BUTTONS := [
	["Move", "move", "Right click: open the move disc"],
	["Attack", "attack", "Ctrl+click an enemy, or press this then click one: close in and keep every gun on it"],
	["Ram", "ram", "R over an enemy, or press this then click one"],
	["Stop", "stop", "Ctrl+S: drop all orders"],
	["Hold fire", "hold", "H: guns quiet until an attack order (toggles)"],
	["Run cold", "cold", "C: cut heat to hide from thermal sensors (toggles)"],
	["EMCON", "emcon", "Shift+C: emission control, cycles 0 radar on / 1 radar off (default) / 2 receive only / 3 silent and off the uplink (Shift+click goes back). Run cold (C) as well to hide properly"],
	["Jam", "jam", "Jammer on or off: screens our ships nearby from enemy radar and lidar and cuts the enemy's links, but needs EMCON 0 and is the loudest thing on EM"],
	["Stance", "stance", "How ships behave when you are not steering them: Neutral holds where it was put, Aggressive chases what it sees, Evasive keeps out of gun range (F5 aggressive, F6 neutral, F7 evasive; click cycles)"],
	["Hide", "hide", "O: get behind the nearest rock from the nearest enemy and stay there (run cold too to drop off most sensors)"],
	["Harvest", "harvest", "J: gather from the nearest source and bring it home, round and round (Shift+J gas, Ctrl+J metal)"],
	["Ferry", "ferry", "B, then click a depot ship: load at the mothership and deliver there, round and round"],
	["Unload", "unload", "N: unload at the nearest depot with room"],
	["Repair", "repair", "K, then click a derelict or one of our ships: repair ships mend it, paying in metal"],
	["Recrew", "recrew", "L, then click a derelict: crew it from the reserve (enemy survivors are taken prisoner); Shift+L rescues its survivors"],
	["Refurbish", "refurbish", "Y, then click a derelict: a repair ship tows it to the nearest yard to be repaired and recrewed; Shift+Y recycles it for metal"],
	["Scripts", "scripts", "F2: edit unit scripts"],
]

# Which buttons a selection can use: shown only if some selected ship has the ability.
const NEEDS := {
	"harvest": "gather", "ferry": "hold", "unload": "hold",
	"repair": "repair", "recrew": "berths", "refurbish": "repair", "jam": "jammer",
}

var main: Node
var _status := Label.new()
var _pick := Label.new()
var _economy := Label.new()
var _fleet := VBoxContainer.new()
var _class_buttons: Array[Button] = []
var _groups := Label.new()
var _summary := Label.new()
var _summary_box := PanelContainer.new()
var _log_box := VBoxContainer.new()
var _log: Array = []                                # [sim time, text, color, real time added, ttl]
var _log_panel: PanelContainer
var _bar_buttons := {}                              # command name -> Button
var _banner := PanelContainer.new()
var _banner_title := Label.new()
var _banner_text := Label.new()
var _banner_dismissed := false
var _since := REFRESH
var _was_linked := {}                               # ship -> linked last refresh (side 0)
var _outcome := ""                                  # "", "victory", "defeat"


func _ready() -> void:
	layer = 2
	var root := Control.new()
	root.set_anchors_preset(Control.PRESET_FULL_RECT)
	root.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(root)

	# Top centre: who is in command, and what a pick-mode click will do.
	var top := VBoxContainer.new()
	_place(top, Control.PRESET_CENTER_TOP, -420, 8, 420, 78)
	top.mouse_filter = Control.MOUSE_FILTER_IGNORE
	root.add_child(top)
	for l in [_status, _economy, _pick]:
		l.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
		l.mouse_filter = Control.MOUSE_FILTER_IGNORE
		l.add_theme_font_size_override("font_size", 14)
		top.add_child(l)
	_pick.add_theme_color_override("font_color", COL_WARN)

	# Left: fleet by class (click to select), then control groups.
	var fleet_panel := _panel(Vector2(12, 40), Vector2(250, 0))
	root.add_child(fleet_panel)
	fleet_panel.add_child(_fleet)
	_fleet.add_child(_caption("FLEET  (click: select class, Shift adds)"))

	# Right: summary of a multi-ship selection (the single-ship panel lives in hud.gd).
	_summary_box = _panel(Vector2.ZERO, Vector2(380, 0))
	_place(_summary_box, Control.PRESET_TOP_RIGHT, -392, 10, -12, 10)
	_summary_box.grow_horizontal = Control.GROW_DIRECTION_BEGIN
	_summary_box.visible = false
	root.add_child(_summary_box)
	_summary.add_theme_color_override("font_color", COL_TEXT)
	_summary.add_theme_font_size_override("font_size", 13)
	_summary_box.add_child(_summary)

	# Bottom right: event log above the command bar.
	var log_panel := _panel(Vector2.ZERO, Vector2(460, 0))
	_log_panel = log_panel
	log_panel.visible = false
	_place(log_panel, Control.PRESET_BOTTOM_RIGHT, -472, -60, -12, -60)
	log_panel.grow_vertical = Control.GROW_DIRECTION_BEGIN
	log_panel.grow_horizontal = Control.GROW_DIRECTION_BEGIN
	root.add_child(log_panel)
	log_panel.add_child(_log_box)
	_log_box.add_child(_caption("EVENTS"))

	var bar := HBoxContainer.new()
	_place(bar, Control.PRESET_BOTTOM_RIGHT, -1400, -48, -12, -12)
	bar.alignment = BoxContainer.ALIGNMENT_END
	root.add_child(bar)
	for b in BUTTONS:
		var btn := Button.new()
		btn.text = b[0]
		btn.tooltip_text = b[2]
		btn.focus_mode = Control.FOCUS_NONE
		btn.pressed.connect(func(): command.emit(b[1]))
		bar.add_child(btn)
		_bar_buttons[b[1]] = btn

	# Centre: victory / defeat.
	_place(_banner, Control.PRESET_CENTER, -260, -110, 260, 40)
	_banner.add_theme_stylebox_override("panel", _style(Color(0.02, 0.04, 0.08, 0.85)))
	_banner.visible = false
	root.add_child(_banner)
	var bv := VBoxContainer.new()
	bv.alignment = BoxContainer.ALIGNMENT_CENTER
	_banner.add_child(bv)
	_banner_title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_banner_title.add_theme_font_size_override("font_size", 44)
	_banner_text.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_banner_text.add_theme_color_override("font_color", COL_TEXT)
	bv.add_child(_banner_title)
	bv.add_child(_banner_text)
	var ok := Button.new()
	ok.text = "Keep watching"
	ok.focus_mode = Control.FOCUS_NONE
	ok.pressed.connect(func(): _banner_dismissed = true; _banner.visible = false)
	bv.add_child(ok)


## Builds the per-class buttons once the sim has started (main.classes is known).
func build() -> void:
	for k in main.classes.size():
		var btn := Button.new()
		btn.alignment = HORIZONTAL_ALIGNMENT_LEFT
		btn.focus_mode = Control.FOCUS_NONE
		btn.flat = true
		btn.add_theme_font_size_override("font_size", 13)
		var cls: int = k
		btn.pressed.connect(func(): select_class.emit(cls, Input.is_key_pressed(KEY_SHIFT)))
		_fleet.add_child(btn)
		_class_buttons.append(btn)
	_groups.add_theme_color_override("font_color", COL_DIM)
	_groups.add_theme_font_size_override("font_size", 12)
	_fleet.add_child(_groups)
	for i in main.ship_sides.size():
		if main.ship_sides[i] == 0:
			_was_linked[i] = true


func set_pick_mode(text: String) -> void:
	_pick.text = text


## One line in the event log, stamped with sim time. It fades out after a while (`briefing`:
## a scenario's instructions, which stay longer).
func log_event(text: String, color := COL_TEXT, briefing := false) -> void:
	_log.append([main.sim.get_time(), text, color, Time.get_ticks_msec() / 1000.0, LOG_TTL_BRIEFING if briefing else LOG_TTL])
	while _log.size() > LOG_LINES:
		_log.pop_front()
	_draw_log()


func outcome() -> String:
	return _outcome


func _process(delta: float) -> void:
	if main == null or main.classes.is_empty():
		return
	_fade_log()
	_since += delta
	if _since < REFRESH:
		return
	_since = 0.0
	var links: PackedInt32Array = main.sim.get_uplinks()
	_refresh_fleet(links)
	_refresh_status(links)
	_refresh_summary(links)
	_refresh_bar()
	_refresh_outcome()


## Only the orders the selection can give: no Harvest for frigates, no Repair without a repair bay.
## Nothing selected: only Scripts.
func _refresh_bar() -> void:
	var has := {}
	for i in main.selected:
		var s: Dictionary = main.sim.get_ship_status(i)
		if main._can_gather(i): has["gather"] = true
		if s.hold_capacity > 0: has["hold"] = true
		if s.repair_rate > 0: has["repair"] = true
		if s.berths > 0: has["berths"] = true
		if s.jam_range > 0: has["jammer"] = true
	var any: bool = not main.selected.is_empty()
	for name in _bar_buttons:
		var b: Button = _bar_buttons[name]
		if name == "scripts":
			b.visible = true
		elif NEEDS.has(name):
			b.visible = has.has(NEEDS[name])
		else:
			b.visible = any
	var em: int = main.selection_emcon()
	_bar_buttons["emcon"].text = "EMCON %s" % (str(em) if em >= 0 else "mixed")
	var st: String = main.selection_stance()
	_bar_buttons["stance"].text = "Stance: %s" % (st.capitalize() if st != "" else "mixed")


func _fade_log() -> void:
	var now := Time.get_ticks_msec() / 1000.0
	var changed := false
	while not _log.is_empty() and now - _log[0][3] > _log[0][4]:
		_log.pop_front()
		changed = true
	if changed:
		_draw_log()
	var labels := _log_box.get_children()
	for k in _log.size():
		if k + 1 < labels.size():
			var left: float = _log[k][4] - (now - _log[k][3])
			(labels[k + 1] as Label).modulate.a = clampf(left / LOG_FADE, 0.0, 1.0)


func _refresh_fleet(links: PackedInt32Array) -> void:
	var alive := []
	var total := []
	var cut := []
	for k in main.classes.size():
		alive.append(0)
		total.append(0)
		cut.append(0)
	for i in main.ship_sides.size():
		if main.ship_sides[i] != 0:
			continue
		var c: int = main.ship_classes[i]
		total[c] += 1
		if main.ship_flags[i] >= 3:
			continue
		alive[c] += 1
		if links[i] == -2:
			cut[c] += 1
		# Log a ship dropping off (or rejoining) the uplink chain.
		var linked: bool = links[i] != -2
		if _was_linked.get(i, true) != linked:
			_was_linked[i] = linked
			if linked:
				log_event("%s %d back on the uplink" % [_name(i), i], COL_GOOD)
			else:
				log_event("%s %d lost uplink: running its script" % [_name(i), i], COL_WARN)
				if main.pings:
					main.pings.ping(main._ship_position(main.curr_xf, i), "uplink", "%s %d: no uplink" % [_name(i), i])
	for k in _class_buttons.size():
		var b := _class_buttons[k]
		b.text = "%-10s %2d / %-2d%s" % [main.classes[k].name, alive[k], total[k], ("   %d cut off" % cut[k]) if cut[k] > 0 else ""]
		b.visible = total[k] > 0
		b.add_theme_color_override("font_color", COL_TEXT if alive[k] > 0 else COL_DIM)
	var g := []
	for n in range(1, 10):
		var members: Array = main.groups.get(n, [])
		var live := 0
		for i in members:
			if main.ship_flags[i] < 3:
				live += 1
		if live > 0:
			g.append("%d: %d" % [n, live])
	_groups.text = "Groups  " + ("   ".join(g) if not g.is_empty() else "(Ctrl+1..9 to set, 1..9 to select)")


func _refresh_status(links: PackedInt32Array) -> void:
	var st: Dictionary = main.sim.get_side_status(0)
	var ours := 0
	var linked := 0
	var enemy_alive := 0
	for i in main.ship_sides.size():
		if main.ship_flags[i] >= 3:
			continue
		if main.ship_sides[i] == 0:
			ours += 1
			if links[i] != -2:
				linked += 1
		else:
			enemy_alive += 1
	var fresh := 0
	for i in main.seen:
		if main.seen[i][1]:
			fresh += 1
	var cmd := "no mothership"
	var col := COL_BAD
	if st.mothership >= 0:
		cmd = "Command: %s %d" % [_name(st.mothership), st.mothership]
		col = COL_TEXT
		if st.takeover:
			cmd += " TAKING COMMAND, uplink down"
			col = COL_WARN
	var enemy := "enemy: %d seen, %d tracked" % [fresh, main.seen.size()]
	if main.god_view:
		enemy += " (%d alive)" % enemy_alive
	_status.text = "%s   |   %d / %d ships on the uplink   |   %s" % [cmd, linked, ours, enemy]
	# Economy: what our depots hold, and what is on its way in holds.
	if st.depot_capacity > 0:
		_economy.text = "GAS %s   METAL %s   (depot room %s each)   in holds: gas %s, metal %s" % [
			_tonnes(st.gas), _tonnes(st.metal), _tonnes(st.depot_capacity), _tonnes(st.cargo_gas), _tonnes(st.cargo_metal)]
	else:
		_economy.text = ""
	_economy.add_theme_color_override("font_color", COL_DIM)
	_status.add_theme_color_override("font_color", col)


func _refresh_summary(links: PackedInt32Array) -> void:
	var sel: Dictionary = main.selected
	_summary_box.visible = sel.size() > 1
	if sel.size() <= 1:
		return
	var by_class := {}
	var health := 0.0
	var health_max := 0.0
	var cold := 0
	var hold := 0
	var cut := 0
	var cruising := 0
	var cargo := 0.0
	var room := 0.0
	var harvesting := 0
	var targets := {}
	for i in sel:
		var s: Dictionary = main.sim.get_ship_status(i)
		var n := _name(i)
		by_class[n] = by_class.get(n, 0) + 1
		health += s.structure
		health_max += s.structure_max
		if s.cold: cold += 1
		if s.hold_fire: hold += 1
		if links[i] == -2: cut += 1
		if s.cruise > 0: cruising += 1
		cargo += s.cargo_gas + s.cargo_metal
		room += s.hold_capacity
		if s.task == 1: harvesting += 1
		var t: int = s.attack_target if s.attack_target >= 0 else main.sim.get_ship_ram(i)
		if t >= 0:
			targets[t] = true
	var parts := []
	for n in by_class:
		parts.append("%d %s" % [by_class[n], n])
	var t := "%d SELECTED\n%s\n" % [sel.size(), ", ".join(parts)]
	t += "structure %d%%\n" % roundi(100.0 * health / maxf(health_max, 1.0))
	if cut > 0: t += "%d cut off (no orders reach them)\n" % cut
	if hold > 0: t += "%d holding fire\n" % hold
	if cold > 0: t += "%d running cold\n" % cold
	if cruising > 0: t += "%d on cruise drive (spooling or cruising)\n" % cruising
	if room > 0: t += "holds %s of %s\n" % [_tonnes(cargo), _tonnes(room)]
	if harvesting > 0: t += "%d harvesting\n" % harvesting
	if not targets.is_empty():
		var names := []
		for k in targets:
			names.append("%s %d" % [_name(k), k])
		t += "attacking " + ", ".join(names) + "\n"
	_summary.text = t.strip_edges()


func _refresh_outcome() -> void:
	if _outcome != "":
		return
	var lost := [true, true]
	for i in main.ship_sides.size():
		if main.ship_flags[i] < 3:
			lost[main.ship_sides[i]] = false
	var ours: Dictionary = main.sim.get_side_status(0)
	var theirs: Dictionary = main.sim.get_side_status(1)
	if ours.defeated or lost[0]:
		_outcome = "defeat"
		_show_banner("DEFEAT", COL_BAD, "No ship is left to command the fleet." if ours.defeated else "The fleet is destroyed.")
	elif theirs.defeated or lost[1]:
		_outcome = "victory"
		_show_banner("VICTORY", COL_GOOD, "The enemy fleet has lost command." if theirs.defeated else "The enemy fleet is destroyed.")


func _show_banner(title: String, color: Color, text: String) -> void:
	log_event("%s: %s" % [title, text], color)
	if _banner_dismissed:
		return
	_banner_title.text = title
	_banner_title.add_theme_color_override("font_color", color)
	_banner_text.text = "%s\nt %.0f s" % [text, main.sim.get_time()]
	_banner.visible = true


func _draw_log() -> void:
	_log_panel.visible = not _log.is_empty()
	while _log_box.get_child_count() > 1:
		var c := _log_box.get_child(1)
		_log_box.remove_child(c)
		c.queue_free()
	for e in _log:
		var l := Label.new()
		l.text = "%6.0f s  %s" % [e[0], e[1]]
		l.add_theme_color_override("font_color", e[2])
		l.add_theme_font_size_override("font_size", 12)
		l.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
		l.custom_minimum_size.x = 440
		l.mouse_filter = Control.MOUSE_FILTER_IGNORE
		_log_box.add_child(l)


static func _tonnes(t: float) -> String:
	if t >= 1.0e6:
		return "%.1f Mt" % (t / 1.0e6)
	if t >= 1.0e4:
		return "%.0f kt" % (t / 1.0e3)
	return "%d t" % roundi(t)


func _name(i: int) -> String:
	return main.classes[main.ship_classes[i]].name


func _caption(text: String) -> Label:
	var l := Label.new()
	l.text = text
	l.add_theme_color_override("font_color", COL_DIM)
	l.add_theme_font_size_override("font_size", 11)
	l.mouse_filter = Control.MOUSE_FILTER_IGNORE
	return l


func _place(c: Control, preset: int, l: float, t: float, r: float, b: float) -> void:
	c.set_anchors_preset(preset)
	c.offset_left = l
	c.offset_top = t
	c.offset_right = r
	c.offset_bottom = b


func _panel(pos: Vector2, min_size: Vector2) -> PanelContainer:
	var p := PanelContainer.new()
	p.position = pos
	p.custom_minimum_size = min_size
	p.mouse_filter = Control.MOUSE_FILTER_IGNORE
	p.add_theme_stylebox_override("panel", _style(Color(0.03, 0.05, 0.09, 0.55)))
	return p


func _style(bg: Color) -> StyleBoxFlat:
	var s := StyleBoxFlat.new()
	s.bg_color = bg
	s.set_content_margin_all(8)
	s.border_color = Color(0.4, 0.6, 0.9, 0.25)
	s.set_border_width_all(1)
	return s
