-- Menders (repair ships): look after wrecks close by when there is no fighting near.
-- Our own derelicts are recrewed (the tender patches the hull first), so their survivors and the
-- hull come back into service. Enemy derelicts are captured the same way while the reserve lasts.
-- Anything farther out, or a tow to a yard, is left to the player (K, L, Y). Idle repair bays mend
-- friendly ships in reach on their own.
--
-- world.wrecks: derelicts {id, side, role, x, y, z, dist, length, health, crew}.
-- me.crew, me.reserve, me.berths, me.repair_rate, me.job ("none", "repair", "recrew", "rescue",
-- "tow", "refurbish", "recycle").
-- repair(id), recrew(id), rescue(id), tow(id, x, y, z), refurbish(id [, yard]), recycle(id [, yard]).

local REACH = 10000   -- m: wrecks this close are ours to deal with
local DANGER = 15000  -- m: no salvage with an enemy this close

function think(me, world)
	if me.job ~= "none" or me.has_order then
		return
	end
	for _, t in world.tracks do
		if t.fresh ~= false and t.dist < DANGER then
			return
		end
	end
	-- Share the wrecks out: every mender works out the same assignment (menders by id, each
	-- taking the nearest wreck not yet taken), so two of them never go for the same one.
	local wanted = {}
	for _, w in world.wrecks do
		if w.dist < REACH and (w.side == me.side or me.reserve > 50) then
			table.insert(wanted, w)
		end
	end
	local menders = { me }
	for _, f in world.friends do
		if f.role == me.role then
			table.insert(menders, f)
		end
	end
	table.sort(menders, function(a, b) return a.id < b.id end)
	local taken = {}
	local best = nil
	for _, m in menders do
		local pick, pickDist = nil, math.huge
		for _, w in wanted do
			if not taken[w.id] then
				local dx, dy, dz = w.x - m.x, w.y - m.y, w.z - m.z
				local d = dx * dx + dy * dy + dz * dz
				if d < pickDist and d < REACH * REACH then -- only wrecks in that mender's own reach
					pick, pickDist = w, d
				end
			end
		end
		if pick then
			taken[pick.id] = true
			if m.id == me.id then
				best = pick
			end
		end
	end
	if best and me.reserve > 0 then
		log("recrewing wreck", best.id)
		recrew(best.id)
	elseif best and best.crew > 0 and me.reserve < me.berths then
		rescue(best.id)
	end
end
