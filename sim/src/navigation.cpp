#include "usg/navigation.h"

#include <algorithm>
#include <cmath>
#include <queue>

namespace usg {

namespace {
double Dist2(const Vec3& a, const Vec3& b) {
	double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
	return dx * dx + dy * dy + dz * dz;
}
// Squared distance from point `c` to segment a-b.
double SegDist2(const Vec3& a, const Vec3& b, const Vec3& c) {
	double d[3] = {b.x - a.x, b.y - a.y, b.z - a.z};
	double m[3] = {c.x - a.x, c.y - a.y, c.z - a.z};
	double len2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
	double t = len2 > 0 ? std::clamp((m[0] * d[0] + m[1] * d[1] + m[2] * d[2]) / len2, 0.0, 1.0) : 0.0;
	double e[3] = {m[0] - t * d[0], m[1] - t * d[1], m[2] - t * d[2]};
	return e[0] * e[0] + e[1] * e[1] + e[2] * e[2];
}
}  // namespace

void Navigator::setObstacles(std::vector<AsteroidDef> obstacles) { obs_ = std::move(obstacles); }

bool Navigator::clear(const Vec3& a, const Vec3& b, double clearance) const {
	for (const AsteroidDef& o : obs_) {
		double r = o.radius + clearance;
		if (SegDist2(a, b, o.center) < r * r) return false;
	}
	return true;
}

Vec3 Navigator::outside(const Vec3& p, double clearance) const {
	Vec3 q = p;
	for (int pass = 0; pass < 3; ++pass)
		for (const AsteroidDef& o : obs_) {
			double r = o.radius + clearance * 1.05;
			double d2 = Dist2(q, o.center);
			if (d2 >= r * r) continue;
			double d = std::sqrt(d2);
			double n[3] = {q.x - o.center.x, q.y - o.center.y, q.z - o.center.z};
			if (d < 1e-6) {
				n[0] = 0;
				n[1] = 1;
				n[2] = 0;
				d = 1;
			}
			q = Vec3{o.center.x + n[0] / d * r, o.center.y + n[1] / d * r, o.center.z + n[2] / d * r};
		}
	return q;
}

std::vector<Vec3> Navigator::plan(const Vec3& a, const Vec3& b0, double clearance) const {
	const Vec3 b = outside(b0, clearance);
	if (clear(a, b, clearance)) return {b};

	// Grid over the rocks that matter (those near the a-b box), plus the endpoints, plus a margin.
	double lo[3] = {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
	double hi[3] = {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
	std::vector<const AsteroidDef*> near;
	double maxR = 0;
	for (const AsteroidDef& o : obs_) {
		double r = o.radius + clearance;
		const double c[3] = {o.center.x, o.center.y, o.center.z};
		bool overlaps = true;
		for (int k = 0; k < 3; ++k) overlaps = overlaps && c[k] + r > lo[k] - 4 * r && c[k] - r < hi[k] + 4 * r;
		if (!overlaps) continue;
		near.push_back(&o);
		maxR = std::max(maxR, r);
	}
	for (const AsteroidDef* o : near) {
		double r = o->radius + clearance;
		const double c[3] = {o->center.x, o->center.y, o->center.z};
		for (int k = 0; k < 3; ++k) {
			lo[k] = std::min(lo[k], c[k] - r);
			hi[k] = std::max(hi[k], c[k] + r);
		}
	}
	double extent = 0;
	for (int k = 0; k < 3; ++k) {
		lo[k] -= 2 * maxR + clearance;
		hi[k] += 2 * maxR + clearance;
		extent = std::max(extent, hi[k] - lo[k]);
	}
	const double cell = std::max(extent / kMaxCells, 200.0);
	int n[3];
	for (int k = 0; k < 3; ++k) n[k] = std::max(1, (int)std::ceil((hi[k] - lo[k]) / cell));
	const size_t total = (size_t)n[0] * n[1] * n[2];
	auto centre = [&](int x, int y, int z) { return Vec3{lo[0] + (x + 0.5) * cell, lo[1] + (y + 0.5) * cell, lo[2] + (z + 0.5) * cell}; };
	auto index = [&](int x, int y, int z) { return ((size_t)z * n[1] + y) * n[0] + x; };
	auto cellOf = [&](const Vec3& p, int out[3]) {
		const double v[3] = {p.x, p.y, p.z};
		for (int k = 0; k < 3; ++k) out[k] = std::clamp((int)((v[k] - lo[k]) / cell), 0, n[k] - 1);
	};
	// 0 unknown, 1 free, 2 blocked: decided lazily as A* reaches a cell.
	std::vector<uint8_t> state(total, 0);
	const double pad = cell * 0.87;  // half the cell diagonal
	auto blocked = [&](size_t id, const Vec3& c) {
		if (!state[id]) {
			state[id] = 1;
			for (const AsteroidDef* o : near) {
				double r = o->radius + clearance + pad;
				if (Dist2(c, o->center) < r * r) {
					state[id] = 2;
					break;
				}
			}
		}
		return state[id] == 2;
	};

	int sa[3], sb[3];
	cellOf(a, sa);
	cellOf(b, sb);
	const size_t start = index(sa[0], sa[1], sa[2]), goal = index(sb[0], sb[1], sb[2]);
	std::vector<float> g(total, INFINITY);
	std::vector<int32_t> from(total, -1);
	using Item = std::pair<float, size_t>;  // f, cell; ties broken by cell index: deterministic
	std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
	auto h = [&](const Vec3& c) { return (float)std::sqrt(Dist2(c, b)); };
	g[start] = 0;
	open.push({h(centre(sa[0], sa[1], sa[2])), start});
	bool found = false;
	while (!open.empty()) {
		auto [f, id] = open.top();
		open.pop();
		if (id == goal) {
			found = true;
			break;
		}
		int x = (int)(id % n[0]), y = (int)((id / n[0]) % n[1]), z = (int)(id / ((size_t)n[0] * n[1]));
		Vec3 c = centre(x, y, z);
		if (f > g[id] + h(c) + 1e-3f) continue;  // stale entry
		for (int dz = -1; dz <= 1; ++dz)
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx) {
					if (!dx && !dy && !dz) continue;
					int X = x + dx, Y = y + dy, Z = z + dz;
					if (X < 0 || Y < 0 || Z < 0 || X >= n[0] || Y >= n[1] || Z >= n[2]) continue;
					size_t nid = index(X, Y, Z);
					Vec3 nc = centre(X, Y, Z);
					if (nid != goal && blocked(nid, nc)) continue;
					float ng = g[id] + (float)(cell * std::sqrt((double)(dx * dx + dy * dy + dz * dz)));
					if (ng < g[nid]) {
						g[nid] = ng;
						from[nid] = (int32_t)id;
						open.push({ng + h(nc), nid});
					}
				}
	}
	if (!found) return {};

	// Cell chain from start to goal, then pull it tight.
	std::vector<Vec3> chain;
	for (int64_t id = (int64_t)goal; id >= 0 && (size_t)id != start; id = from[id]) {
		int x = (int)(id % n[0]), y = (int)((id / n[0]) % n[1]), z = (int)(id / ((size_t)n[0] * n[1]));
		chain.push_back(centre(x, y, z));
	}
	std::reverse(chain.begin(), chain.end());
	if (!chain.empty()) chain.back() = b;
	else chain.push_back(b);
	std::vector<Vec3> path;
	Vec3 at = a;
	size_t k = 0;
	while (k < chain.size()) {
		size_t far = k;
		for (size_t m = chain.size(); m-- > k;)
			if (clear(at, chain[m], clearance)) {
				far = m;
				break;
			}
		path.push_back(chain[far]);
		at = chain[far];
		k = far + 1;
	}
	return path;
}

}  // namespace usg
