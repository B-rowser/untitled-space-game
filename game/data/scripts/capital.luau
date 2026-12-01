-- Capital ships (motherships): hold station unless the player moves them, and keep the heavy
-- guns on the biggest enemy in range; small craft only when nothing bigger is there.
-- The big mounts are slow to come round (about 4 degrees a second), so switching targets
-- costs time: this is what lets a flank group get in on the stern.
--
-- Same API as default.luau.

function think(me, world)
	local best, score = nil, -math.huge
	for _, t in world.tracks do
		if t.fresh ~= false then
			-- In range: biggest first. Out of range: nearest, so the guns are already trained.
			local s = (t.dist <= me.gun_range and t.length * 1000 or 0) - t.dist
			if s > score then
				best, score = t, s
			end
		end
	end
	if best then
		attack(best.id)
	end
end
