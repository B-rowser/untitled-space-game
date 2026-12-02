-- Default unit behaviour, used by every ship unless a script named after its role exists
-- (fighter.luau, corvette.luau, frigate.luau, cruiser.luau, capital.luau).
--
-- think(me, world) runs a few times a second for each ship.
--   me            this ship: id, side, role, x y z, vx vy vz, fx fy fz (nose), health (0..1),
--                 accel, accel_max, turn (0..1), gun_range, sensor_range, cruise_speed, length,
--                 guns, has_order (the player is steering it), time, memory (yours to keep)
--   world.tracks  enemy ships your side knows about: id, role, x y z, vx vy vz, dist, length,
--                 fresh (seen on the latest sensor pass), age (s since seen), bands (1 eye, 2 heat,
--                 4 radar, 8 lidar, 16 EM, 32 grav), error (m the position may be off; role
--                 "unknown" and length 0 when only heat, EM or grav saw it).
--                 Lost tracks are dead-reckoned guesses; guns only fire at fresh ones.
--   world.friends your side's other ships (same fields plus health)
-- Orders: move(x, y, z), stop(), attack(id), approach(id), hide(), hold_fire(), fire_at_will(), run_cold(on), log(...)
-- Save the file while the game runs and every ship using it picks up the change.

local STANDOFF = { fighter = 0.35, corvette = 0.5, frigate = 0.7, cruiser = 0.8, capital = 0.85 }

local UNKNOWN_REACH = 20000 -- m: a contact we cannot classify (heat, EM or grav only) is left alone beyond this

local function nearest(list)
	local best, bestDist = nil, math.huge
	for _, t in list do
		local d = t.dist
		if t.role == "unknown" and d > UNKNOWN_REACH then
			continue -- a far blip on heat, EM or grav: not worth chasing on our own
		end
		if t.fresh == false then
			d += 20000 -- prefer what we can see now; chase a lost track only if nothing else
		end
		if d < bestDist then
			best, bestDist = t, d
		end
	end
	return best
end

local function centroid(list)
	local x, y, z = 0, 0, 0
	for _, t in list do
		x, y, z = x + t.x, y + t.y, z + t.z
	end
	local n = math.max(#list, 1)
	return x / n, y / n, z / n
end

function think(me, world)
	local target = nearest(world.tracks)
	if target then
		attack(target.id)
	end
	if me.has_order then
		me.memory.ordered = true
		return -- the player is steering this ship; just keep shooting
	end

	-- The player's move just ended: stay where we were put and shoot what comes into range, the
	-- way the player expects, rather than wandering off after the nearest enemy. A new order
	-- from the player replaces this; getting badly hurt still pulls the ship back.
	if me.memory.ordered then
		me.memory.ordered = false
		me.memory.hold = { x = me.x, y = me.y, z = me.z }
	end
	if me.memory.hold and me.health >= 0.25 then
		local h = me.memory.hold
		local dx, dy, dz = h.x - me.x, h.y - me.y, h.z - me.z
		if dx * dx + dy * dy + dz * dz > me.length * me.length * 4 then
			move(h.x, h.y, h.z) -- pushed off the spot (a collision, drift after cruise): go back
		else
			stop()
		end
		return
	end

	if target and me.health < 0.25 and #world.friends > 0 then
		-- Badly hurt: fall back behind the fleet, on the far side from the enemy.
		local cx, cy, cz = centroid(world.friends)
		local dx, dy, dz = cx - target.x, cy - target.y, cz - target.z
		local d = math.max(math.sqrt(dx * dx + dy * dy + dz * dz), 1)
		move(cx + dx / d * 1500, cy + dy / d * 1500, cz + dz / d * 1500)
		if not me.memory.fell_back then
			me.memory.fell_back = true
			log(me.role, me.id, "falling back")
		end
		return
	end

	if not target then
		stop()
		return
	end

	-- Hold at a range that suits the hull: close in if too far, back off if too close.
	local want = me.gun_range * (STANDOFF[me.role] or 0.7)
	-- A rough track (heard on EM or felt on grav, not seen) misses at range: close in until it firms up.
	if (target.error or 0) > 100 then want = math.min(want, 1500) end
	local dx, dy, dz = target.x - me.x, target.y - me.y, target.z - me.z
	if target.dist > want * 3 and (target.error or 0) <= 100 then
		-- A long way off: an attack run. It flies past the target and brakes beyond it, so the
		-- braking burn points the bow guns at the target instead of showing it the stern.
		approach(target.id)
	elseif target.dist > want then
		local k = (target.dist - want) / target.dist
		move(me.x + dx * k, me.y + dy * k, me.z + dz * k)
	elseif target.dist < want * 0.6 then
		local k = (want - target.dist) / math.max(target.dist, 1)
		move(me.x - dx * k, me.y - dy * k, me.z - dz * k)
	else
		stop()
	end
end
