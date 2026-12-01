# Generates game/data/maps/m1.json, the M1 playtest map. Format: docs/maps.md.
# Two fleets 240 km apart, an asteroid cluster between them, and a nebula off to one side: the
# flank route a group can take running cold.
import json, math, os, random

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'game', 'data', 'maps', 'm1.json')
rng = random.Random(1)

rocks = []
while len(rocks) < 45:
    # A flattened cloud of rocks around the middle, bigger ones nearer the centre.
    r = rng.uniform(0, 1) ** 0.7 * 45000
    th = rng.uniform(0, 2 * math.pi)
    p = [r * math.cos(th), rng.gauss(0, 6000), r * math.sin(th) * 0.8]
    size = rng.uniform(800, 2500) * (2.2 if r < 15000 else 1.0)
    if any(math.dist(p, q['at']) < size + q['radius'] + 1500 for q in rocks):
        continue
    rocks.append({'at': [round(x) for x in p], 'radius': round(size)})

doc = {
    'name': 'M1: the cluster and the cloud',
    'spawn': [
        {'at': [0, 0, -120000], 'facing': [0, 0, 1]},
        {'at': [0, 0, 120000], 'facing': [0, 0, -1]},
    ],
    'asteroids': rocks,
    'nebulae': [
        {'at': [95000, 0, 0], 'radius': 45000, 'visual': 0.15, 'thermal': 0.4},
    ],
    'debris': [
        {'at': [0, 0, 0], 'half': 50000, 'pieces': 150000},
        {'at': [0, 0, -120000], 'half': 15000, 'pieces': 20000},
        {'at': [0, 0, 120000], 'half': 15000, 'pieces': 20000},
    ],
}
s = json.dumps(doc, indent=1)
import re
s = re.sub(r'\[\s+([^\[\]{}]*?)\s+\]', lambda m: '[' + re.sub(r'\s+', ' ', m.group(1)) + ']', s)
s = re.sub(r'\{\s+("at"[^{}]*?)\s+\}', lambda m: '{' + re.sub(r'\n\s*', ' ', m.group(1)) + '}', s)
open(OUT, 'w').write(s + '\n')
print('rocks', len(rocks), 'radius range', min(q['radius'] for q in rocks), max(q['radius'] for q in rocks))
