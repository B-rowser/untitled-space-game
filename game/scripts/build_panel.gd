## Production (docs/economy.md): with one of our yards selected (the mothership or a cruiser), a
## panel at the bottom left lists the hulls it can build, each with its cost and build time, and
## the yard's queue. Click a hull to queue one (Shift: five); click a queued job to cancel it (a
## paid job is refunded). Build orders go over the uplink like any other order.
##
## A job is paid from the yard's own depot and crewed from its reserve when it reaches the head of
## the queue; until then it shows what it is waiting for. A damaged repair bay builds slower.
class_name BuildPanel
extends CanvasLayer

const REFRESH := 0.25
const COL_TEXT := Color(0.8, 0.87, 1.0)
const COL_DIM := Color(0.55, 0.62, 0.75)
const COL_WARN := Color(1.0, 0.8, 0.3)

var main: Node
var yard := -1                                   # the yard shown, -1 none
var _box := PanelContainer.new()
var _title := Label.new()
var _depot := Label.new()
var _hulls := VBoxContainer.new()
var _queue := VBoxContainer.new()
var _since := REFRESH
var _hull_buttons := {}                          # hull class -> Button


func _ready() -> void:
	layer = 2
	var root := Control.new()
	root.set_anchors_preset(Control.PRESET_FULL_RECT)
	root.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(root)
	_box.set_anchors_preset(Control.PRESET_BOTTOM_LEFT)
	_box.offset_left = 12
	_box.offset_bottom = -40
	_box.offset_top = -40
	_box.grow_vertical = Control.GROW_DIRECTION_BEGIN
	_box.custom_minimum_size = Vector2(330, 0)
	var st := StyleBoxFlat.new()
	st.bg_color = Color(0.02, 0.04, 0.08, 0.72)
	st.set_content_margin_all(8)
	_box.add_theme_stylebox_override("panel", st)
	_box.visible = false
	root.add_child(_box)
	var v := VBoxContainer.new()
	_box.add_child(v)
	for l in [_title, _depot]:
		l.add_theme_font_size_override("font_size", 13)
		l.add_theme_color_override("font_color", COL_TEXT if l == _title else COL_DIM)
		v.add_child(l)
	v.add_child(_hulls)
	var q := Label.new()
	q.text = "QUEUE  (click to cancel)"
	q.add_theme_font_size_override("font_size", 11)
	q.add_theme_color_override("font_color", COL_DIM)
	v.add_child(q)
	v.add_child(_queue)


func _process(delta: float) -> void:
	if main == null or main.classes.is_empty():
		return
	_since += delta
	if _since < REFRESH:
		return
	_since = 0.0
	var y := _selected_yard()
	if y != yard:
		yard = y
		_build_hull_list()
	_box.visible = yard >= 0
	if yard >= 0:
		_refresh()


## The one selected ship, if it is one of our working yards.
func _selected_yard() -> int:
	if main.selected.size() != 1:
		return -1
	var i: int = main.selected.keys()[0]
	if main.ship_sides[i] != 0 or main.ship_flags[i] >= 3:
		return -1
	return i if main.sim.get_ship_status(i).is_yard else -1


func _build_hull_list() -> void:
	for c in _hulls.get_children():
		c.queue_free()
	_hull_buttons.clear()
	if yard < 0:
		return
	for c in main.classes.size():
		if not main.sim.can_build(yard, c):
			continue
		var b := Button.new()
		b.alignment = HORIZONTAL_ALIGNMENT_LEFT
		b.focus_mode = Control.FOCUS_NONE
		b.add_theme_font_size_override("font_size", 13)
		var hull: int = c
		b.pressed.connect(func(): order(hull, 5 if Input.is_key_pressed(KEY_SHIFT) else 1))
		_hulls.add_child(b)
		_hull_buttons[c] = b


## Queue `count` of hull class `hull` at the shown yard.
func order(hull: int, count := 1) -> void:
	if yard < 0:
		return
	var st: Dictionary = main.sim.get_ship_status(yard)
	if not st.linked:
		main.hud.show_report("The yard is off the uplink")
		return
	var room: int = 10 - st.build_queue.size() - main.sim.get_orders_in_flight(yard)
	var n := mini(count, room)
	for k in n:
		main.sim.order_build(yard, hull)
	if n <= 0:
		main.hud.show_report("The queue is full")
	else:
		main.panel.log_event("%s: building %d %s" % [_yard_name(), n, main.classes[hull].name])


func cancel(index: int) -> void:
	if yard >= 0:
		main.sim.cancel_build(yard, index)


## Build time at this yard: the cost's seconds are quoted at the reference rate (400).
func _time_here(seconds: float, rate: float) -> float:
	return seconds * 400.0 / maxf(rate, 1.0)


func _refresh() -> void:
	var st: Dictionary = main.sim.get_ship_status(yard)
	var rate: float = st.repair_rate
	_title.text = "BUILD  at %s%s" % [_yard_name(), "" if rate > 0.0 else "  (repair bay out: no work)"]
	_depot.text = "Depot %s metal, %s gas   Reserve %d crew" % [
		CommandPanel._tonnes(st.pool_metal), CommandPanel._tonnes(st.pool_gas), st.reserve]
	for c in _hull_buttons:
		var cost: Dictionary = main.sim.get_build_cost(c)
		var b: Button = _hull_buttons[c]
		var t := _time_here(cost.seconds, rate)
		b.text = "%-10s %s metal  %s gas  %d crew  %s" % [main.classes[c].name, CommandPanel._tonnes(cost.metal),
			CommandPanel._tonnes(cost.gas), cost.crew, _clock(t)]
		var short: bool = st.pool_metal < cost.metal or st.pool_gas < cost.gas or st.reserve < cost.crew
		b.add_theme_color_override("font_color", COL_DIM if short else COL_TEXT)
		b.tooltip_text = "%s (%s). Click: queue one, Shift+click: five. %s" % [main.classes[c].name, main.classes[c].role,
			"Not enough in the depot yet: it will wait at the head of the queue." if short else ""]
	var q: Array = st.build_queue
	var rows := _queue.get_children()
	while rows.size() < q.size() + 1:
		var b := Button.new()
		b.flat = true
		b.alignment = HORIZONTAL_ALIGNMENT_LEFT
		b.focus_mode = Control.FOCUS_NONE
		b.add_theme_font_size_override("font_size", 12)
		var k := rows.size()
		b.pressed.connect(func(): cancel(k))
		_queue.add_child(b)
		rows = _queue.get_children()
	for k in rows.size():
		var b: Button = rows[k]
		b.visible = k < q.size() or (k == q.size() and main.sim.get_orders_in_flight(yard) > 0)
		if k >= q.size():
			b.text = "  orders on their way up the uplink"
			b.disabled = true
			continue
		b.disabled = false
		var j: Dictionary = q[k]
		var name: String = main.classes[j.hull].name
		if k > 0:
			b.text = "%d. %s" % [k + 1, name]
			b.add_theme_color_override("font_color", COL_DIM)
		elif not j.paid:
			b.text = "1. %s  waiting for %s" % [name, _wanting(st, j.hull)]
			b.add_theme_color_override("font_color", COL_WARN)
		else:
			var done: float = 1.0 - j.left / maxf(j.total, 0.001)
			b.text = "1. %s  %d%%  %s left" % [name, roundi(done * 100.0), _clock(_time_here(j.left, rate))]
			b.add_theme_color_override("font_color", COL_TEXT)


func _wanting(st: Dictionary, hull: int) -> String:
	var cost: Dictionary = main.sim.get_build_cost(hull)
	var w := []
	if st.pool_metal < cost.metal:
		w.append("metal")
	if st.pool_gas < cost.gas:
		w.append("gas")
	if st.reserve < cost.crew:
		w.append("crew")
	return " and ".join(w) if not w.is_empty() else "the bay"


func _yard_name() -> String:
	return "%s %d" % [main.classes[main.ship_classes[yard]].name, yard]


static func _clock(s: float) -> String:
	if s >= 3600.0:
		return "%dh%02dm" % [int(s / 3600.0), int(fmod(s, 3600.0) / 60.0)]
	if s >= 60.0:
		return "%dm%02ds" % [int(s / 60.0), int(fmod(s, 60.0))]
	return "%ds" % int(s)
