-- Default unit behaviour, used by every ship unless a script named after its role exists
-- (fighter.luau, corvette.luau, frigate.luau, cruiser.luau, capital.luau).
--
-- think(me, world) runs a few times a second for each ship.
--   me            this ship: id, side, role, x y z, vx vy vz, fx fy fz (nose), health (0..1),
--                 accel, accel_max, turn (0..1), gun_range (the longest, missiles included),
--                 fight_range (where most guns reach), sensor_range, cruise_speed, length,
--                 guns, has_order (the player is steering it), time, memory (yours to keep)
--   world.tracks  enemy ships your side knows about: id, role, x y z, vx vy vz, dist, length,
--                 fresh (seen on the latest sensor pass), age (s since seen), bands (1 eye, 2 heat,
--                 4 radar, 8 lidar, 16 EM, 32 grav), error (m the position may be off; role
--                 "unknown" and length 0 when only heat, EM or grav saw it).
--                 Lost tracks are dead-reckoned guesses; guns only fire at fresh ones.
--   world.friends your side's other ships (same fields plus health)
-- Orders: move(x, y, z), stop(), attack(id), approach(id), orbit(id, radius), hide(), hold_fire(), fire_at_will(), run_cold(on), log(...)
-- Save the file while the game runs and every ship using it picks up the change.
--
-- Stance: the player's stance setting (F5 aggressive, F6 neutral, F7 evasive) runs a copy of this
-- script with `local STANCE = "aggressive"` (or "evasive") in front; plain, STANCE is nil: neutral.
--   neutral     after a player move, hold that spot and shoot what comes into range
--   aggressive  never hold: go after the nearest enemy, even a far unknown blip
--   evasive     never close in: keep the nearest enemy beyond gun range, fall back early

local STANDOFF = { fighter = 0.35, corvette = 0.5, frigate = 0.6, cruiser = 0.6, capital = 0.8 } -- of fight_range

local UNKNOWN_REACH = 20000 -- m: a contact we cannot classify (heat, EM or grav only) is left alone beyond this
local stance = STANCE or "neutral"

local function nearest(list)
	local best, bestDist = nil, math.huge
	for _, t in list do
		local d = t.dist
		if t.role == "unknown" and d > UNKNOWN_REACH and stance ~= "aggressive" then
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
	if stance == "aggressive" then
		me.memory.hold = nil -- aggressive: no holding a spot, go and fight
	end

	if stance == "evasive" and target then
		-- Keep the nearest enemy beyond our gun range (and theirs, roughly): back straight away
		-- from it when it comes closer; otherwise stay put (or on the held spot).
		local keep = me.gun_range * 1.3
		if target.dist < keep then
			local dx, dy, dz = me.x - target.x, me.y - target.y, me.z - target.z
			local d = math.max(target.dist, 1)
			local k = (keep * 1.2 - d) / d
			move(me.x + dx * k, me.y + dy * k, me.z + dz * k)
			return
		end
	end

	if me.memory.hold and me.health >= (stance == "evasive" and 0.5 or 0.25) then
		local h = me.memory.hold
		local dx, dy, dz = h.x - me.x, h.y - me.y, h.z - me.z
		if dx * dx + dy * dy + dz * dz > me.length * me.length * 4 then
			move(h.x, h.y, h.z) -- pushed off the spot (a collision, drift after cruise): go back
		else
			stop()
		end
		return
	end

	if target and me.health < (stance == "evasive" and 0.5 or (stance == "aggressive" and 0.1 or 0.25)) and #world.friends > 0 then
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
	if stance == "evasive" then
		stop() -- out of reach already (see above): wait here
		return
	end

	-- Fight at a range that suits the hull, circling the target rather than parking in front of it.
	-- The hull turns on its own to bring the most guns to bear (docs/flight.md).
	local want = me.fight_range * (STANDOFF[me.role] or 0.7)
	-- A rough track (heard on EM or felt on grav, not seen) misses at range: close in until it firms up.
	if (target.error or 0) > 100 then want = math.min(want, 1500) end
	local dx, dy, dz = target.x - me.x, target.y - me.y, target.z - me.z
	if target.dist > want * 3 and (target.error or 0) <= 100 then
		-- A long way off: an attack run. It flies past the target and brakes beyond it, so the
		-- braking burn points the bow guns at the target instead of showing it the stern.
		approach(target.id)
	elseif target.dist > want * 1.4 then
		-- Close in no faster than the ship can shed when it gets there: a run at full cruise flashes past.
		local k = (target.dist - want) / target.dist
		move(me.x + dx * k, me.y + dy * k, me.z + dz * k, math.max(me.cruise_speed * 3, target.dist / 300))
	else
		orbit(target.id, want)
	end
end
