## Contextual right click and queued orders (after Homeworld 2 and 3).
##
## Right click with ships selected does what the thing under the cursor suggests:
## - an enemy: attack it
## - a derelict, or one of our damaged ships, when the selection can help: repair (and recrew a
##   derelict when something selected has a crew reserve)
## - one of our other ships: move to it
## - empty space: the move disc (move_widget.gd), as before
## Alt + right click on a ship, or a right click with nothing selected, opens the ship's menu.
##
## Ctrl + any of those queues the order instead: each ship works through its queue, taking the
## next order when the current one ends. The queue is held here, in the UI; the sim only ever sees
## one order at a time, through the same calls as before. A new order without Ctrl clears the queue.
## Queued waypoints are drawn as a dim path from the ship through each stop.
class_name OrderQueue
extends Node3D

const COL_PATH := Color(0.45, 1.0, 0.6, 0.28)
const COL_ATTACK := Color(1.0, 0.4, 0.3, 0.4)
const COL_REPAIR := Color(0.45, 0.8, 1.0, 0.4)
const PICK_RADIUS := 18.0         # px around a ship marker that counts as clicking it
const SETTLE := 0.5               # s of sim time, on top of the uplink delay, before checking an order is done
const REPAIR_BELOW := 0.95        # one of our ships below this hull fraction counts as damaged

var main: Node                    # main.gd
var _queue := {}                  # ship -> Array of orders {kind, pos (map coords), target}
var _current := {}                # ship -> the queued order being carried out now
var _sent_at := {}                # ship -> sim time from which the current queued order should be under way
var _mesh := ImmediateMesh.new()


func _ready() -> void:
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.vertex_color_use_as_albedo = true
	mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	mat.no_depth_test = true
	var mi := MeshInstance3D.new()
	mi.mesh = _mesh
	mi.material_override = mat
	mi.custom_aabb = AABB(Vector3(-3e6, -3e6, -3e6), Vector3(6e6, 6e6, 6e6))
	mi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	add_child(mi)


# --- the queue -------------------------------------------------------------------------------

## Orders waiting for `ship` (not counting the one it is on).
func pending(ship: int) -> Array:
	return _queue.get(ship, [])


## The ship was given an order directly (no Ctrl): drop whatever it had queued.
func clear_ship(ship: int) -> void:
	_queue.erase(ship)
	_current.erase(ship)
	_sent_at.erase(ship)


## Add an order to `ship`'s queue; an idle ship with nothing queued starts on it at once.
## order: {kind: "move", pos: map coords} or {kind: "attack" | "repair" | "recrew", target: ship}.
func add(ship: int, order: Dictionary) -> void:
	if not _queue.has(ship):
		_queue[ship] = []
	_queue[ship].append(order)
	if not _busy(ship):
		_next(ship)


## Where the ship will be when its queue is done (view coords): the last queued stop, else its
## current move destination, else where it is now. The move disc opens from here when queuing.
func last_point(ship: int) -> Vector3:
	var q: Array = pending(ship)
	for k in range(q.size() - 1, -1, -1):
		var p: Variant = _order_point(q[k])
		if p != null:
			return p
	if _current.has(ship):
		var p: Variant = _order_point(_current[ship])
		if p != null:
			return p
	var dest: Variant = main.move_widget.destination(ship)
	if dest != null:
		return dest
	return main._ship_position(main.curr_xf, ship)


func _order_point(o: Dictionary) -> Variant:
	if o.kind == "move":
		return o.pos - main.world_origin
	var t: int = o.target
	if t >= 0 and t < main.ship_sides.size():
		return main._ship_position(main.curr_xf, t)
	return null


func _busy(ship: int) -> bool:
	if main.sim.get_orders_in_flight(ship) > 0:
		return true   # an order still on its way up the uplink
	if _sent_at.has(ship) and main.sim.get_time() < _sent_at[ship]:
		return true
	var st: Dictionary = main.sim.get_ship_status(ship)
	var aim: int = st.attack_target
	return st.player_order or st.job != 0 or (aim >= 0 and main.ship_flags[aim] < 3)


func _next(ship: int) -> void:
	_current.erase(ship)
	var q: Array = pending(ship)
	while not q.is_empty():
		var o: Dictionary = q.pop_front()
		if _send(ship, o):
			_current[ship] = o
			_sent_at[ship] = main.sim.get_time() + main.sim.get_order_delay(ship) + SETTLE
			break
	if q.is_empty():
		_queue.erase(ship)


## Send one order to the sim; false if it no longer makes sense (target gone, can't help).
func _send(ship: int, o: Dictionary) -> bool:
	var sim: SimBattle = main.sim
	match o.kind:
		"move":
			var dest: Vector3 = o.pos - main.world_origin
			sim.order_move(ship, dest, main.world_origin)
			main.move_widget.remember(ship, dest)
			return true
		"attack":
			if main.ship_flags[o.target] >= 3:
				return false
			sim.order_attack(ship, o.target)
			return true
		"repair":
			if sim.get_ship_status(ship).repair_rate <= 0.0 or main.ship_flags[o.target] >= 4:
				return false
			sim.order_repair(ship, o.target)
			return true
		"recrew":
			if sim.get_ship_status(ship).berths <= 0 or main.ship_flags[o.target] != 3:
				return false
			sim.order_recrew(ship, o.target)
			return true
	return false


func _process(_delta: float) -> void:
	if main == null or main.classes.is_empty():
		return
	for ship in _queue.keys():
		if ship >= main.ship_flags.size() or main.ship_flags[ship] >= 3:
			clear_ship(ship)
		elif not _busy(ship):
			_next(ship)
	for ship in _current.keys():
		if not _queue.has(ship) and not _busy(ship):
			_current.erase(ship)
			_sent_at.erase(ship)
	_draw_paths()


# --- contextual right click --------------------------------------------------------------------

## What a right click at `mouse` would do with the current selection: {kind, target}, kind one of
## "attack", "repair" (with "recrew" too for a derelict), "move_to", "menu", "" (empty space).
func context_at(mouse: Vector2) -> Dictionary:
	var hit := _ship_at(mouse)
	if hit < 0:
		return {"kind": "", "target": -1}
	if main.selected.is_empty():
		return {"kind": "menu", "target": hit}
	var flag: int = main.ship_flags[hit]
	if main.ship_sides[hit] != 0 and flag < 3:
		return {"kind": "attack", "target": hit}
	if flag == 3:
		if _selection_can("repair_rate") or _selection_can("berths"):
			return {"kind": "repair", "target": hit}
		return {"kind": "menu", "target": hit}
	if main.selected.has(hit):
		return {"kind": "menu", "target": hit}
	var st: Dictionary = main.sim.get_ship_status(hit)
	if st.structure < st.structure_max * REPAIR_BELOW and _selection_can("repair_rate"):
		return {"kind": "repair", "target": hit}
	return {"kind": "move_to", "target": hit}


## Handle a right click at `mouse`. Returns true if it was used (a ship was under the cursor).
func right_click(mouse: Vector2, queued: bool, menu: bool) -> bool:
	var c := context_at(mouse)
	if c.kind == "":
		return false
	var t: int = c.target
	if menu or c.kind == "menu":
		main.overlay.open_ship_menu(t, mouse)
		return true
	var ships: Array = main.selected.keys()
	match c.kind:
		"attack":
			for i in ships:
				_give(i, {"kind": "attack", "target": t}, queued)
			main.hud.flash_order(main._ship_position(main.curr_xf, t), "attack")
			main.panel.log_event("%d ships %s %s" % [ships.size(), "will attack" if queued else "attacking", _name(t)])
		"repair":
			var n := 0
			for i in ships:
				if i == t:
					continue
				var st: Dictionary = main.sim.get_ship_status(i)
				if not st.linked:
					continue
				if st.repair_rate > 0.0:
					_give(i, {"kind": "repair", "target": t}, queued)
					n += 1
				elif st.berths > 0 and main.ship_flags[t] == 3:
					_give(i, {"kind": "recrew", "target": t}, queued)
					n += 1
			if n == 0:
				main.hud.show_report("Nothing selected that can help %s is on the uplink" % _name(t))
				return true
			main.hud.flash_order(main._ship_position(main.curr_xf, t), "repair")
			main.panel.log_event("%d ships %s %s" % [n, "will help" if queued else "helping", main.wreck_report(t)])
		"move_to":
			# Fly to the friend, keeping the formation; stop short so nobody lands on it.
			var to: Vector3 = main._ship_position(main.curr_xf, t)
			var centre: Vector3 = main._selection_centroid()
			var back := (centre - to).normalized() * maxf(500.0, main.classes[main.ship_classes[t]].length * 3.0)
			for i in ships:
				var off: Vector3 = (main._ship_position(main.curr_xf, i) - centre).limit_length(MoveWidget.OFFSET_LIMIT)
				var dest: Vector3 = main.clamp_to_map(to + back + off)
				_give(i, {"kind": "move", "pos": dest + main.world_origin}, queued)
			main.hud.flash_order(to, "move")
	return true


## Give one order now (clearing the queue) or add it to the queue.
func _give(ship: int, o: Dictionary, queued: bool) -> void:
	if queued:
		add(ship, o)
		return
	main.move_widget.forget(ship)   # also clears this ship's queue
	_send(ship, o)


func _selection_can(field: String) -> bool:
	for i in main.selected:
		if main.sim.get_ship_status(i)[field] > 0:
			return true
	return false


## The ship under the cursor: ours, a visible enemy, or a derelict (broken-up ships don't count).
func _ship_at(mouse: Vector2) -> int:
	var best := -1
	var best_d := PICK_RADIUS
	for i in main.ship_sides.size():
		var flag: int = main.ship_flags[i] if i < main.ship_flags.size() else 0
		if flag >= 4:
			continue
		if main.ship_sides[i] != 0 and flag < 3 and not main.overlay._visible_enemy(i):
			continue
		var sp: Variant = main._screen_pos(i)
		if sp != null and (sp as Vector2).distance_to(mouse) < best_d:
			best_d = (sp as Vector2).distance_to(mouse)
			best = i
	return best


func _name(i: int) -> String:
	return "%s %d" % [main.classes[main.ship_classes[i]].name, i]


# --- drawing ---------------------------------------------------------------------------------

func _draw_paths() -> void:
	_mesh.clear_surfaces()
	var lines := PackedVector3Array()
	var colors := PackedColorArray()
	for ship in main.selected:
		var q: Array = pending(ship)
		if q.is_empty():
			continue
		var from: Vector3 = last_current(ship)
		for o in q:
			var p: Variant = _order_point(o)
			if p == null:
				continue
			var c := COL_PATH if o.kind == "move" else (COL_ATTACK if o.kind == "attack" else COL_REPAIR)
			lines.append_array([from, p])
			colors.append_array([c, c])
			var s: float = maxf(2.0, main.rig.camera.global_position.distance_to(p) * 0.008)
			for ax in [Vector3(s, 0, 0), Vector3(0, 0, s), Vector3(0, s, 0)]:
				lines.append_array([p - ax, p + ax])
				colors.append_array([Color(c, c.a * 2.0), Color(c, c.a * 2.0)])
			from = p
	if lines.is_empty():
		return
	_mesh.surface_begin(Mesh.PRIMITIVE_LINES)
	for k in lines.size():
		_mesh.surface_set_color(colors[k])
		_mesh.surface_add_vertex(lines[k])
	_mesh.surface_end()


## Where the path to the queued stops starts: the current order's point, else the ship.
func last_current(ship: int) -> Vector3:
	if _current.has(ship):
		var p: Variant = _order_point(_current[ship])
		if p != null:
			return p
	var dest: Variant = main.move_widget.destination(ship)
	if dest != null:
		return dest
	return main._ship_position(main.curr_xf, ship)
