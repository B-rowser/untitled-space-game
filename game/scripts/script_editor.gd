## In-game editor for unit scripts (data/scripts/*.luau). F2 or the Scripts button opens it.
##
## Pick a script, edit it, Save (Ctrl+S) writes the file and reloads it in the sim; a compile
## error is shown and the old version keeps running. "Assign to selection" hands the selected
## ships to the script on screen. "New" starts a script from default.luau under a new name.
## Editing a file outside the game still works: main.gd reloads files whose time stamp changes.
class_name UnitScriptEditor
extends CanvasLayer

var main: Node
var _box := PanelContainer.new()
var _picker := OptionButton.new()
var _code := CodeEdit.new()
var _status := Label.new()
var _new_name := LineEdit.new()
var _current := ""
var _dirty := false


func _ready() -> void:
	layer = 3
	_box.set_anchors_preset(Control.PRESET_CENTER)
	_box.offset_left = -470
	_box.offset_right = 470
	_box.offset_top = -330
	_box.offset_bottom = 300
	var style := StyleBoxFlat.new()
	style.bg_color = Color(0.02, 0.035, 0.06, 0.94)
	style.border_color = Color(0.4, 0.6, 0.9, 0.5)
	style.set_border_width_all(1)
	style.set_content_margin_all(10)
	_box.add_theme_stylebox_override("panel", style)
	_box.visible = false
	add_child(_box)

	var v := VBoxContainer.new()
	_box.add_child(v)
	var top := HBoxContainer.new()
	v.add_child(top)
	var title := Label.new()
	title.text = "UNIT SCRIPTS"
	title.add_theme_color_override("font_color", Color(0.55, 0.62, 0.75))
	top.add_child(title)
	_picker.item_selected.connect(func(k): _open(_picker.get_item_text(k)))
	top.add_child(_picker)
	_new_name.placeholder_text = "new script name"
	_new_name.custom_minimum_size.x = 150
	top.add_child(_new_name)
	top.add_child(_button("New", _new_script))
	var spacer := Control.new()
	spacer.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	top.add_child(spacer)
	top.add_child(_button("Assign to selection", _assign))
	top.add_child(_button("Save  Ctrl+S", _save))
	top.add_child(_button("Revert", func(): _open(_current)))
	top.add_child(_button("Close  F2", close))

	_code.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_code.gutters_draw_line_numbers = true
	_code.indent_use_spaces = false
	_code.auto_brace_completion_enabled = true
	_code.add_theme_font_size_override("font_size", 14)
	_code.text_changed.connect(func(): _dirty = true; _show_status())
	_code.gui_input.connect(_code_input)
	var hl := CodeHighlighter.new()
	for w in ["local", "function", "end", "if", "then", "else", "elseif", "for", "in", "do", "while",
			"return", "and", "or", "not", "nil", "true", "false", "break", "continue", "repeat", "until"]:
		hl.add_keyword_color(w, Color(1.0, 0.55, 0.5))
	hl.number_color = Color(0.6, 0.9, 0.7)
	hl.symbol_color = Color(0.75, 0.8, 0.9)
	hl.function_color = Color(0.5, 0.8, 1.0)
	hl.member_variable_color = Color(0.85, 0.85, 1.0)
	hl.add_color_region("--", "", Color(0.45, 0.55, 0.5), true)
	hl.add_color_region("\"", "\"", Color(1.0, 0.85, 0.5))
	_code.syntax_highlighter = hl
	v.add_child(_code)

	_status.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_status.add_theme_font_size_override("font_size", 13)
	v.add_child(_status)


func is_open() -> bool:
	return _box.visible


func toggle() -> void:
	if _box.visible:
		close()
	else:
		open()


func open() -> void:
	_box.visible = true
	_fill_picker()
	# Start on the script the (first) selected ship runs, else the one on screen last time.
	var want := _current
	if not main.selected.is_empty():
		want = main.sim.get_ship_script(main.selected.keys()[0])
	if not main.unit_scripts.has(want):
		want = "default"
	if want != _current or not _dirty:
		_open(want)
	_code.grab_focus()


func close() -> void:
	_box.visible = false
	_code.release_focus()


func _fill_picker() -> void:
	_picker.clear()
	var names: Array = main.unit_scripts.keys()
	names.sort()
	for n in names:
		_picker.add_item(n)


func _open(name: String) -> void:
	if not main.unit_scripts.has(name):
		return
	_current = name
	for k in _picker.item_count:
		if _picker.get_item_text(k) == name:
			_picker.select(k)
	_code.text = main.unit_scripts[name].text
	_code.clear_undo_history()
	_dirty = false
	_show_status()


func _save() -> void:
	if _current == "":
		return
	var path: String = main.unit_scripts[_current].path
	var f := FileAccess.open(path, FileAccess.WRITE)
	if f == null:
		_set_status("Could not write %s (%s)" % [path, error_string(FileAccess.get_open_error())], Color(1, 0.4, 0.3))
		return
	f.store_string(_code.text)
	f.close()
	var err: String = main.apply_script(_current, path, _code.text)
	_dirty = false
	if err == "":
		_set_status("Saved and reloaded %s.luau: %s" % [_current, _users(_current)], Color(0.45, 1.0, 0.6))
	else:
		_set_status("Saved, but it does not compile; ships keep the old version.\n" + err, Color(1, 0.4, 0.3))


func _assign() -> void:
	if main.selected.is_empty():
		_set_status("Select some ships first.", Color(1, 0.8, 0.3))
		return
	var n := 0
	for i in main.selected:
		if main.sim.set_ship_script(i, _current):
			n += 1
	_set_status("%d ships now run %s.luau" % [n, _current], Color(0.45, 1.0, 0.6))


func _new_script() -> void:
	var name := _new_name.text.strip_edges().to_lower().replace(" ", "_")
	if not name.is_valid_identifier():
		_set_status("A script name is letters, digits and _ (not starting with a digit).", Color(1, 0.8, 0.3))
		return
	if main.unit_scripts.has(name):
		_open(name)
		return
	var path: String = Designs.SCRIPT_DIR.path_join(name + ".luau")
	var text: String = main.unit_scripts["default"].text if main.unit_scripts.has("default") else "function think(me, world)\nend\n"
	var f := FileAccess.open(path, FileAccess.WRITE)
	if f == null:
		_set_status("Could not create %s" % path, Color(1, 0.4, 0.3))
		return
	f.store_string(text)
	f.close()
	main.apply_script(name, path, text)
	_new_name.text = ""
	_fill_picker()
	_open(name)
	_set_status("Created %s.luau from default. Assign it to ships to use it." % name, Color(0.45, 1.0, 0.6))


func _code_input(event: InputEvent) -> void:
	if event is InputEventKey and event.pressed and event.ctrl_pressed and event.keycode == KEY_S:
		_save()
		_code.accept_event()
	elif event is InputEventKey and event.pressed and event.keycode in [KEY_F2, KEY_ESCAPE]:
		close()
		_code.accept_event()


func _show_status() -> void:
	if _current == "":
		return
	_set_status("%s.luau%s   used by: %s" % [_current, "  (unsaved)" if _dirty else "", _users(_current)], Color(0.6, 0.68, 0.8))


func _users(name: String) -> String:
	var n := 0
	for i in main.ship_sides.size():
		if main.ship_sides[i] == 0 and main.ship_flags.size() > i and main.ship_flags[i] < 3 and main.sim.get_ship_script(i).get_slice(":", 0) == name:
			n += 1
	return "%d of your ships" % n


func _set_status(text: String, color: Color) -> void:
	_status.text = text
	_status.add_theme_color_override("font_color", color)


func _button(text: String, f: Callable) -> Button:
	var b := Button.new()
	b.text = text
	b.focus_mode = Control.FOCUS_NONE
	b.pressed.connect(f)
	return b
