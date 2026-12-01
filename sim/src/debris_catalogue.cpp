#include "usg/debris_catalogue.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace usg {

namespace {

constexpr int64_t kCellBias = 1 << 20;

uint64_t CellKey(int64_t x, int64_t y, int64_t z) {
	return (uint64_t(x + kCellBias) << 42) | (uint64_t(y + kCellBias) << 21) | uint64_t(z + kCellBias);
}

int64_t CellOf(double v, double cell) {
	return (int64_t)std::floor(v / cell);
}

}  // namespace

DebrisCatalogue::DebrisCatalogue(Settings settings, std::vector<b3HullData*> shapes, float density)
	: settings_(settings), shapes_(std::move(shapes)), densities_(shapes_.size(), density) {}

uint16_t DebrisCatalogue::addShape(b3HullData* hull, float density) {
	shapes_.push_back(hull);
	densities_.push_back(density);
	return (uint16_t)(shapes_.size() - 1);
}

b3Quat DebrisCatalogue::orientationAt(uint32_t id, double t) const {
	const DebrisRecord& r = records_[id];
	b3Quat q0 = {{r.q0[0], r.q0[1], r.q0[2]}, r.q0[3]};
	b3Vec3 w = {r.w[0], r.w[1], r.w[2]};
	float wl = b3Length(w);
	if (wl <= 1e-6f) return q0;
	return b3NormalizeQuat(b3MulQuat(b3MakeQuatFromAxisAngle(b3MulSV(1.0f / wl, w), (float)(wl * (t - r.t0))), q0));
}

DebrisCatalogue::~DebrisCatalogue() {
	if (pending_.valid()) pending_.wait();
}

uint32_t DebrisCatalogue::add(const DebrisRecord& r) {
	records_.push_back(r);
	records_.back().flags &= ~DebrisRecord::kAwake;
	records_.back().body = -1;
	sleptAt_.push_back(r.t0);
	stamp_.push_back(0);
	uint32_t id = (uint32_t)(records_.size() - 1);
	if (grid_) dirty_.push_back(id);  // not in any grid yet
	return id;
}

Vec3 DebrisCatalogue::positionAt(uint32_t id, double t) const {
	const DebrisRecord& r = records_[id];
	double dt = t - r.t0;
	return Vec3{r.x0[0] + r.v[0] * dt, r.x0[1] + r.v[1] * dt, r.x0[2] + r.v[2] * dt};
}

DebrisCatalogue::Slim DebrisCatalogue::SlimOf(const DebrisRecord& r) {
	Slim s;
	s.t0 = r.t0;
	for (int k = 0; k < 3; ++k) {
		s.x0[k] = r.x0[k];
		s.v[k] = r.v[k];
	}
	s.cold = !(r.flags & DebrisRecord::kAwake);
	return s;
}

std::unique_ptr<DebrisCatalogue::Grid> DebrisCatalogue::BuildGrid(std::vector<Slim> snap, double tStart, double tEnd,
																  double snapshotTime, double cell) {
	auto g = std::make_unique<Grid>();
	g->tStart = tStart;
	g->tEnd = tEnd;
	g->snapshotTime = snapshotTime;
	g->snapshotCount = snap.size();
	std::vector<std::pair<uint64_t, uint32_t>> entries;
	entries.reserve(snap.size() * 2);
	uint64_t cells[64];
	for (uint32_t id = 0; id < snap.size(); ++id) {
		const Slim& r = snap[id];
		if (!r.cold) continue;
		double a[3], b[3];
		for (int k = 0; k < 3; ++k) {
			a[k] = r.x0[k] + r.v[k] * (tStart - r.t0);
			b[k] = r.x0[k] + r.v[k] * (tEnd - r.t0);
		}
		// Sample the path every half cell and record each distinct cell it passes through.
		double len = std::sqrt((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]));
		int steps = std::min(62, 1 + (int)std::ceil(len / (0.5 * cell)));
		int n = 0;
		for (int s = 0; s <= steps; ++s) {
			double f = (double)s / steps;
			uint64_t key = CellKey(CellOf(a[0] + (b[0] - a[0]) * f, cell), CellOf(a[1] + (b[1] - a[1]) * f, cell),
								   CellOf(a[2] + (b[2] - a[2]) * f, cell));
			bool seen = false;
			for (int i = 0; i < n; ++i) seen |= cells[i] == key;
			if (!seen && n < 64) cells[n++] = key;
		}
		for (int i = 0; i < n; ++i) entries.emplace_back(cells[i], id);
	}
	std::sort(entries.begin(), entries.end());
	g->keys.resize(entries.size());
	g->ids.resize(entries.size());
	for (size_t i = 0; i < entries.size(); ++i) {
		g->keys[i] = entries[i].first;
		g->ids[i] = entries[i].second;
	}
	return g;
}

void DebrisCatalogue::buildInitialIndex(double now) {
	auto t0 = std::chrono::steady_clock::now();
	std::vector<Slim> snap(records_.size());
	for (size_t i = 0; i < records_.size(); ++i) snap[i] = SlimOf(records_[i]);
	grid_ = BuildGrid(std::move(snap), now, now + settings_.window + settings_.lookahead, now, settings_.cellSize);
	stats_.lastIndexBuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	stats_.indexBuilds++;
	dirty_.clear();
}

// Grids are scheduled on fixed times so results never depend on thread timing: grid k covers
// [Tk, Tk + window + lookahead]. At Tk + window/2 the main thread starts copying a slim snapshot,
// a slice per tick so no tick pays for a million-record copy; when the copy is done, grid k+1
// builds on a worker thread and is swapped in at exactly Tk+1, waiting if the build is late.
// Pieces that change after the snapshot started are in dirty_ and are checked directly.
void DebrisCatalogue::update(double now) {
	const double W = settings_.window, L = settings_.lookahead, cell = settings_.cellSize;
	double nextStart = grid_->tStart + W;
	if (!snapshotting_ && !pending_.valid() && now >= grid_->tStart + 0.5 * W) {
		snapshotting_ = true;
		snapCursor_ = 0;
		snapTime_ = now;
		snapTarget_ = records_.size();
		snap_.clear();
		snap_.reserve(snapTarget_);  // address space only; pages are touched slice by slice
	}
	if (snapshotting_) {
		size_t chunk = snapTarget_ / kSnapshotTicks + 1;
		size_t end = std::min(snapTarget_, snapCursor_ + chunk);
		for (size_t i = snapCursor_; i < end; ++i) snap_.push_back(SlimOf(records_[i]));
		snapCursor_ = end;
		if (snapCursor_ == snapTarget_) {
			snapshotting_ = false;
			double snapTime = snapTime_;
			pending_ = std::async(std::launch::async, [snap = std::move(snap_), nextStart, W, L, snapTime, cell]() mutable {
				return BuildGrid(std::move(snap), nextStart, nextStart + W + L, snapTime, cell);
			});
			snap_ = {};
		}
	}
	if (pending_.valid() && now >= nextStart) {
		auto t0 = std::chrono::steady_clock::now();
		grid_ = pending_.get();
		stats_.lastIndexBuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		stats_.indexBuilds++;
		// keep pieces that went cold or were added after the new grid's snapshot started
		std::vector<uint32_t> keep;
		for (uint32_t id : dirty_)
			if (!(records_[id].flags & DebrisRecord::kAwake) &&
				(sleptAt_[id] >= grid_->snapshotTime || id >= grid_->snapshotCount))
				keep.push_back(id);
		dirty_.swap(keep);
	}
}

bool DebrisCatalogue::SegmentHitsBox(const DebrisRecord& r, double t0, double t1, const AABB& box) {
	// Slab test on the parametric path p(t) = x0 + v (t - r.t0), t in [t0, t1], box grown by radius.
	double lo = t0, hi = t1;
	for (int k = 0; k < 3; ++k) {
		double p = r.x0[k] + r.v[k] * (t0 - r.t0);
		double bl = box.lo[k] - r.radius, bh = box.hi[k] + r.radius;
		if (std::fabs(r.v[k]) < 1e-9) {
			if (p < bl || p > bh) return false;
			continue;
		}
		double ta = t0 + (bl - p) / r.v[k], tb = t0 + (bh - p) / r.v[k];
		if (ta > tb) std::swap(ta, tb);
		lo = std::max(lo, ta);
		hi = std::min(hi, tb);
		if (lo > hi) return false;
	}
	return true;
}

void DebrisCatalogue::queryCold(const AABB& box, double t0, double t1, std::vector<uint32_t>& out) {
	size_t first = out.size();
	if (++stampValue_ == 0) {
		std::fill(stamp_.begin(), stamp_.end(), 0);
		stampValue_ = 1;
	}
	auto consider = [&](uint32_t id) {
		if (stamp_[id] == stampValue_) return;
		stamp_[id] = stampValue_;
		const DebrisRecord& r = records_[id];
		if (r.flags & DebrisRecord::kAwake) return;
		if (SegmentHitsBox(r, t0, t1, box)) out.push_back(id);
	};
	const double c = settings_.cellSize;
	int64_t lo[3], hi[3];
	for (int k = 0; k < 3; ++k) {
		lo[k] = CellOf(box.lo[k] - c * 0.05, c);
		hi[k] = CellOf(box.hi[k] + c * 0.05, c);
	}
	for (int64_t x = lo[0]; x <= hi[0]; ++x)
		for (int64_t y = lo[1]; y <= hi[1]; ++y)
			for (int64_t z = lo[2]; z <= hi[2]; ++z) {
				uint64_t key = CellKey(x, y, z);
				auto it = std::lower_bound(grid_->keys.begin(), grid_->keys.end(), key);
				for (size_t i = it - grid_->keys.begin(); i < grid_->keys.size() && grid_->keys[i] == key; ++i)
					consider(grid_->ids[i]);
			}
	for (uint32_t id : dirty_) consider(id);
	std::sort(out.begin() + first, out.end());  // deterministic order
}

void DebrisCatalogue::wake(uint32_t id, PhysicsWorld& world, double now) {
	DebrisRecord& r = records_[id];
	if (r.flags & DebrisRecord::kAwake) return;
	BodyState st{};
	st.globalPosition = positionAt(id, now);
	// constant spin: rotate q0 by |w| * dt about w
	b3Vec3 w = {r.w[0], r.w[1], r.w[2]};
	st.rotation = orientationAt(id, now);
	st.linearVelocity = {r.v[0], r.v[1], r.v[2]};
	st.angularVelocity = w;
	BodyHandle h = world.createHullAtCenter(st, shapes_[r.shape], densities_[r.shape]);
	int32_t slot;
	if (!freeSlots_.empty()) {
		slot = freeSlots_.back();
		freeSlots_.pop_back();
		bodies_[slot] = h;
	} else {
		slot = (int32_t)bodies_.size();
		bodies_.push_back(h);
	}
	r.body = slot;
	r.flags |= DebrisRecord::kAwake;
	awake_.insert(std::lower_bound(awake_.begin(), awake_.end(), id), id);
	stats_.wakes++;
}

void DebrisCatalogue::sleep(uint32_t id, PhysicsWorld& world, double now) {
	DebrisRecord& r = records_[id];
	if (!(r.flags & DebrisRecord::kAwake)) return;
	BodyHandle h = bodies_[r.body];
	BodyState st = world.centerState(h);
	float dv = std::fabs(st.linearVelocity.x - r.v[0]) + std::fabs(st.linearVelocity.y - r.v[1]) +
			   std::fabs(st.linearVelocity.z - r.v[2]);
	if (dv > 1e-3f) r.flags |= DebrisRecord::kTouched;
	r.t0 = now;
	r.x0[0] = st.globalPosition.x;
	r.x0[1] = st.globalPosition.y;
	r.x0[2] = st.globalPosition.z;
	r.v[0] = st.linearVelocity.x;
	r.v[1] = st.linearVelocity.y;
	r.v[2] = st.linearVelocity.z;
	r.q0[0] = st.rotation.v.x;
	r.q0[1] = st.rotation.v.y;
	r.q0[2] = st.rotation.v.z;
	r.q0[3] = st.rotation.s;
	r.w[0] = st.angularVelocity.x;
	r.w[1] = st.angularVelocity.y;
	r.w[2] = st.angularVelocity.z;
	world.destroy(h);
	freeSlots_.push_back(r.body);
	r.body = -1;
	r.flags &= ~DebrisRecord::kAwake;
	sleptAt_[id] = now;
	dirty_.push_back(id);
	awake_.erase(std::lower_bound(awake_.begin(), awake_.end(), id));
	stats_.sleeps++;
}

CatalogueStats DebrisCatalogue::stats() const {
	CatalogueStats s = stats_;
	s.awake = (int)awake_.size();
	s.indexEntries = grid_ ? grid_->keys.size() : 0;
	s.dirty = dirty_.size();
	return s;
}

uint64_t DebrisCatalogue::hash() const {
	uint64_t h = 1469598103934665603ull;
	auto add = [&](const void* p, size_t n) {
		const auto* c = static_cast<const unsigned char*>(p);
		for (size_t i = 0; i < n; ++i) {
			h ^= c[i];
			h *= 1099511628211ull;
		}
	};
	for (const DebrisRecord& r : records_) {
		add(&r.t0, sizeof r.t0);
		add(r.x0, sizeof r.x0);
		add(r.v, sizeof r.v);
		add(r.q0, sizeof r.q0);
		add(r.w, sizeof r.w);
		add(&r.flags, sizeof r.flags);
	}
	return h;
}

size_t DebrisCatalogue::memoryBytes() const {
	size_t grid = grid_ ? grid_->keys.capacity() * 8 + grid_->ids.capacity() * 4 : 0;
	return records_.capacity() * sizeof(DebrisRecord) + sleptAt_.capacity() * 8 + stamp_.capacity() * 4 + grid;
}

}  // namespace usg
