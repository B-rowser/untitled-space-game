## Event pings: short-lived markers in the world where something happened (a new contact, a ship
## lost or killed, a battle going well or badly, a ship cut off from the uplink). They replace
## reading the event log during play: you see where it happened. Off screen, a ping becomes an
## arrow on the screen edge pointing at it.
##
## A ping shrinks in from a large ring to a small one (draws the eye), holds, then fades. Pings of
## the same kind close together merge and count up ("3 contacts") instead of stacking.
## Battles are tracked from hit events: a battle ping (corner brackets) sits over the fighting
## while hits keep landing and is green when we deal more damage than we take, red otherwise.
##
## Recent events are kept (newest first) so a key can take the camera to them: the last one, and
## on each further press the one before (focus_last_event).
##
## Reads events from main.gd; never touches the sim.
class_name Pings
extends CanvasLayer

const KINDS := {
	"contact": {"color": Color(1.0, 0.45, 0.35), "life": 5.0},
	"lost": {"color": Color(1.0, 0.25, 0.2), "life": 6.0},
	"kill": {"color": Color(0.45, 1.0, 0.6), "life": 4.0},
	"uplink": {"color": Color(1.0, 0.8, 0.3), "life": 5.0},
	"info": {"color": Color(0.5, 0.85, 1.0), "life": 5.0},
}
const GROW_TIME := 0.45          # s: the ring closes in from START_PX to END_PX
const START_PX := 70.0
const END_PX := 16.0
const FADE := 1.2                # s of fade at the end of a ping's life
const MERGE_DIST := 8000.0       # m: same-kind pings this close merge
const EDGE_MARGIN := 28.0        # px from the side edges for off-screen arrows
const EDGE_MARGIN_V := 72.0      # px from top and bottom (clear of the status line and the order bar)
const BATTLE_CELL := 15000.0     # m: hits are pooled into battles on this grid
const BATTLE_LINGER := 6.0       # s a battle ping stays after its last hit
const BATTLE_WINDOW := 10.0      # s of damage counted for the good/bad colour
const BATTLE_MIN_HITS := 6       # hits before a battle gets a ping
const HISTORY := 12              # recent events kept for the focus key
const CYCLE_RESET := 4.0         # s: a press after this long starts again from the newest event

var main: Node
var enabled := true
var _pings: Array = []           # {pos (map coords), kind, label, count, born, life}
var _battles := {}               # cell Vector3i -> {pos, ours, theirs, last, hits, log: [[t, ours?, dmg]]}
var _draw := Control.new()
var _font: Font
var history: Array = []          # newest first: {pos (map coords), label, kind}
var _cycle := -1                 # index into history of the last event focused
var _cycle_at := -100.0


func _ready() -> void:
	layer = 1
	_draw.set_anchors_preset(Control.PRESET_FULL_RECT)
	_draw.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_draw.draw.connect(_on_draw)
	add_child(_draw)
	_font = ThemeDB.fallback_font


func _now() -> float:
	return Time.get_ticks_msec() / 1000.0


## A ping at `pos` (view coordinates, as the sim's event positions are).
func ping(pos: Vector3, kind: String, label: String) -> void:
	var at: Vector3 = pos + main.world_origin
	var now := _now()
	for p in _pings:
		if p.kind == kind and p.pos.distance_to(at) < MERGE_DIST and now - p.born < p.life - FADE:
			p.count += 1
			p.born = now - GROW_TIME  # refresh without replaying the grow
			p.label = label
			_remember(at, _text_for(p), kind)
			return
	_pings.append({"pos": at, "kind": kind, "label": label, "count": 1, "born": now, "life": KINDS[kind].life})
	_remember(at, label, kind)


func _remember(at: Vector3, label: String, kind: String) -> void:
	# The same event growing (a merged ping, a battle going on) moves to the front, not a new entry.
	for k in history.size():
		if history[k].kind == kind and history[k].pos.distance_to(at) < MERGE_DIST:
			history.remove_at(k)
			break
	history.push_front({"pos": at, "label": label, "kind": kind})
	if history.size() > HISTORY:
		history.resize(HISTORY)


## The next event to look at (view coords and label), newest first; each press within a few
## seconds steps one further back. Empty when nothing has happened yet.
func next_event() -> Dictionary:
	if history.is_empty():
		return {}
	var now := _now()
	if now - _cycle_at > CYCLE_RESET:
		_cycle = -1
	_cycle = (_cycle + 1) % history.size()
	_cycle_at = now
	var e: Dictionary = history[_cycle]
	return {"pos": e.pos - main.world_origin, "label": e.label, "index": _cycle}


## A hit on `ship` at `pos` (view coordinates): feeds the battle tracker.
func note_hit(pos: Vector3, ship: int, damage: float) -> void:
	if ship < 0 or ship >= main.ship_sides.size():
		return
	var at: Vector3 = pos + main.world_origin
	var ours: bool = main.ship_sides[ship] == 0
	# Only battles we can know about: our ship hit, or a hit on an enemy we can see.
	if not ours and not main.god_view and not (main.seen.has(ship) and main.seen[ship][1]):
		return
	var cell := Vector3i((at / BATTLE_CELL).floor())
	var now := _now()
	var b: Dictionary = _battles.get(cell, {"pos": at, "last": now, "hits": 0, "log": []})
	b.pos = b.pos.lerp(at, 0.1)
	b.last = now
	b.hits += 1
	if b.hits == BATTLE_MIN_HITS:
		_remember(b.pos, "battle", "battle")
	b.log.append([now, ours, damage])
	_battles[cell] = b


func _process(_delta: float) -> void:
	var now := _now()
	_pings = _pings.filter(func(p): return now - p.born < p.life)
	for cell in _battles.keys():
		var b: Dictionary = _battles[cell]
		if now - b.last > BATTLE_LINGER:
			_battles.erase(cell)
			continue
		b.log = b.log.filter(func(e): return now - e[0] < BATTLE_WINDOW)
	_draw.visible = enabled
	_draw.queue_redraw()


## Battle state for tests and the sensors view: [{pos (view coords), good, hits}].
func battles() -> Array:
	var out := []
	for cell in _battles:
		var b: Dictionary = _battles[cell]
		if b.hits >= BATTLE_MIN_HITS:
			out.append({"pos": b.pos - main.world_origin, "good": _good(b), "hits": b.hits})
	return out


func _good(b: Dictionary) -> bool:
	var dealt := 0.0
	var taken := 0.0
	for e in b.log:
		if e[1]:
			taken += e[2]
		else:
			dealt += e[2]
	return dealt >= taken


func active() -> Array:
	return _pings


func _on_draw() -> void:
	if main == null or main.classes.is_empty():
		return
	var cam: Camera3D = main.rig.camera
	var rect := _draw.get_viewport_rect()
	var now := _now()
	for p in _pings:
		var age: float = now - p.born
		var col: Color = KINDS[p.kind].color
		var alpha := clampf((p.life - age) / FADE, 0.0, 1.0)
		var text: String = _text_for(p)
		var at: Vector3 = p.pos - main.world_origin
		var screen: Variant = _on_screen(cam, at, rect)
		if screen == null:
			_edge_arrow(cam, at, rect, Color(col, alpha), text)
			continue
		var t := clampf(age / GROW_TIME, 0.0, 1.0)
		var r := lerpf(START_PX, END_PX, 1.0 - pow(1.0 - t, 3.0))
		_draw.draw_arc(screen, r, 0.0, TAU, 40, Color(col, alpha * (0.5 + 0.5 * t)), 2.0)
		if t >= 1.0:
			# A slow pulse while it holds.
			var pulse := fmod(age - GROW_TIME, 1.2) / 1.2
			_draw.draw_arc(screen, END_PX + 14.0 * pulse, 0.0, TAU, 32, Color(col, alpha * 0.5 * (1.0 - pulse)), 1.0)
		_text(screen + Vector2(END_PX + 6.0, 4.0), text, Color(col, alpha))
	for b in battles():
		var screen: Variant = _on_screen(cam, b.pos, rect)
		var col := Color(0.45, 1.0, 0.6) if b.good else Color(1.0, 0.35, 0.3)
		var label := "BATTLE  " + ("winning" if b.good else "losing")
		if screen == null:
			_edge_arrow(cam, b.pos, rect, Color(col, 0.8), label)
			continue
		_brackets(screen, 34.0, Color(col, 0.85))
		_text(screen + Vector2(40, -26), label, Color(col, 0.9))


func _text_for(p: Dictionary) -> String:
	if p.count == 1:
		return p.label
	match p.kind:
		"lost": return "lost %d ships" % p.count
		"kill": return "%d kills" % p.count
	return "%s  x%d" % [p.label, p.count]


func _on_screen(cam: Camera3D, at: Vector3, rect: Rect2) -> Variant:
	if cam.is_position_behind(at):
		return null
	var s := cam.unproject_position(at)
	if not rect.grow(-4.0).has_point(s):
		return null
	return s


func _edge_arrow(cam: Camera3D, at: Vector3, rect: Rect2, col: Color, text: String) -> void:
	# Direction to the point in screen space; for points behind the camera, flip it.
	var centre := rect.size * 0.5
	var s := cam.unproject_position(at)
	var d := s - centre
	if cam.is_position_behind(at):
		d = -d
	if d.length() < 1.0:
		d = Vector2(0, 1)
	var half := centre - Vector2(EDGE_MARGIN, EDGE_MARGIN_V)
	var k := minf(half.x / maxf(absf(d.x), 0.001), half.y / maxf(absf(d.y), 0.001))
	var p := centre + d * k
	var dir := d.normalized()
	var side := Vector2(-dir.y, dir.x)
	_draw.draw_colored_polygon(PackedVector2Array([p + dir * 12.0, p - dir * 6.0 + side * 8.0, p - dir * 6.0 - side * 8.0]), col)
	var tw := _font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, 12).x if _font else text.length() * 7.0
	var tp := p - dir * 22.0 - Vector2(tw * 0.5, -4.0)
	tp.x = clampf(tp.x, 4.0, rect.size.x - tw - 4.0)
	tp.y = clampf(tp.y, 14.0, rect.size.y - 4.0)
	_text(tp, text, col)


func _brackets(c: Vector2, r: float, col: Color) -> void:
	var l := r * 0.4
	for sx in [-1.0, 1.0]:
		for sy in [-1.0, 1.0]:
			var corner := c + Vector2(sx * r, sy * r)
			_draw.draw_line(corner, corner - Vector2(sx * l, 0), col, 2.0)
			_draw.draw_line(corner, corner - Vector2(0, sy * l), col, 2.0)


func _text(at: Vector2, text: String, col: Color) -> void:
	if _font == null:
		return
	_draw.draw_string_outline(_font, at, text, HORIZONTAL_ALIGNMENT_LEFT, -1, 12, 3, Color(0, 0, 0, col.a * 0.8))
	_draw.draw_string(_font, at, text, HORIZONTAL_ALIGNMENT_LEFT, -1, 12, col)
