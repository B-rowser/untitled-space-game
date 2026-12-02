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
	local best, bestDist = nil, REACH
	for _, w in world.wrecks do
		local wanted = w.side == me.side or me.reserve > 50
		if wanted and w.dist < bestDist then
			best, bestDist = w, w.dist
		end
	end
	if best and me.reserve > 0 then
		log("recrewing wreck", best.id)
		recrew(best.id)
	elseif best and best.crew > 0 and me.reserve < me.berths then
		rescue(best.id)
	end
end
