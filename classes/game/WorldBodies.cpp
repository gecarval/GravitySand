// Body motion (M8). Part of World, kept in its own file.
//
// Every few ticks the connected lumps of solids and liquids are found, cell
// by cell; cells up to _bodyReach apart count as connected, so spray just
// above a surface stays in its body's frame instead of hitting it at the
// body's full speed. Lumps of at least `bodyMinCells` become bodies. Each tick a body is pulled by the other bodies' centres of mass
// and the attractors, and moves as a whole: when its carried movement adds
// up to a cell, every particle shifts one cell. That is a change of frame,
// so particles asleep inside it stay asleep, and its grains feel only its
// own gravity (localGravity subtracts the body's acceleration).
#include "World.hpp"
#include "Profiler.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>

namespace {

bool isGasParticle(const MaterialRegistry &materials, const Particle &particle) {
	return materials.at(particle.material).getKind() == Substance::Kind::Gas;
}

float massOf(const MaterialRegistry &materials, const Particle &particle) {
	return materials.at(particle.material).getProperties().density;
}

} // namespace

const std::vector<World::Body> &World::getBodies() const noexcept {
	return _bodies;
}

const World::Body *World::bodyOf(const Particle &particle) const noexcept {
	if (particle.body == 0 || particle.body > _bodies.size()) return nullptr;
	return &_bodies[particle.body - 1u];
}

// Raw moves for a shifting body: no neighbour wake, `still` kept.
World &World::lift(std::int32_t x, std::int32_t y) {
	Chunk *chunk = findChunk(x >> _shift, y >> _shift);
	chunk->cells[local(x, y)] = -1;
	--chunk->count;
	chunk->changed = true;
	chunk->pixelsDirty = true;
	return *this;
}

World &World::drop(std::size_t index, std::int32_t x, std::int32_t y) {
	Chunk	 *chunk = chunkAt(x, y, true);
	Particle &particle = _particles[index];
	particle.x = x;
	particle.y = y;
	chunk->cells[local(x, y)] = static_cast<std::int32_t>(index);
	++chunk->count;
	chunk->changed = true;
	chunk->pixelsDirty = true;
	return *this;
}

bool World::touchesAnything(const Particle &particle) const {
	for (const Direction &step : directions) {
		const Cell cell = probe(particle.x + step.x, particle.y + step.y);
		if (cell == Cell::Occupied || cell == Cell::Blocked) return true;
	}
	return false;
}

// Particles leaving their body keep its velocity as their own.
World &World::dissolveBodies() {
	if (_bodies.empty() && !_bodiesLabelled) return *this;
	for (Particle &particle : _particles) {
		if (const Body *body = bodyOf(particle)) {
			particle.velocityX += body->velocityX;
			particle.velocityY += body->velocityY;
		}
		particle.body = 0;
	}
	_bodies.clear();
	_members.clear();
	_bodyLoss.clear();
	_bodiesLabelled = false;
	return *this;
}

World &World::updateBodies(const StepContext &context,
						   const Settings &settings) {
	PROFILE_ZONE("bodies");
	const Settings::Gravity &gravity = settings.gravity;
	if (!gravity.nbody || !gravity.bodyMotion || _uniformOn) {
		_compute.bodiesReason =
			!gravity.nbody || !gravity.bodyMotion
				? "off"
				: "off (uniform gravity is on)";
		return dissolveBodies();
	}
	_bodyMinCells = static_cast<std::size_t>(gravity.bodyMinCells);
	const std::uint64_t interval =
		static_cast<std::uint64_t>(std::max(1.0f, gravity.bodyInterval));
	if (!_bodiesLabelled || _tick - _labelTick >= interval) labelBodies();
	// Member lists only change with labelling or a change of particle
	// indices or materials; otherwise last tick's still hold (radii and
	// measured centres lag by at most a labelling interval).
	if (_labelTick == _tick || _gatheredLayout != _layout) {
		gatherBodies();
		_gatheredLayout = _layout;
	}
	_bodyLoss.assign(2 * _bodies.size(), 0);
	if (_pendingOrbit) startOrbit(gravity.strength);
	pullBodies(gravity);
	return moveBodies(context);
}

// After the scan, what a body's grains lost becomes the body's: a grain
// that lands on its body (or crumbles into it) keeps its momentum.
World &World::applyBodyLoss() {
	const std::size_t count = std::min(_bodies.size(), _bodyLoss.size() / 2);
	for (std::size_t b = 0; b < count; ++b) {
		Body &body = _bodies[b];
		if (body.mass <= 0.0) continue;
		body.velocityX += static_cast<float>(
			static_cast<double>(_bodyLoss[2 * b]) / (_lossScale * body.mass));
		body.velocityY += static_cast<float>(
			static_cast<double>(_bodyLoss[2 * b + 1]) / (_lossScale * body.mass));
	}
	_bodyLoss.assign(_bodyLoss.size(), 0);
	return *this;
}

// Scan threads add to the same body: integer atomics keep the sum exact and
// independent of their order.
void World::loseMomentum(const Particle &particle, float x, float y) {
	if (particle.body == 0 || 2u * particle.body > _bodyLoss.size()) return;
	if (x == 0.0f && y == 0.0f) return;
	const double	   mass = massOf(_materials, particle) * _lossScale;
	const std::size_t slot = 2u * (particle.body - 1u);
	std::atomic_ref<std::int64_t>(_bodyLoss[slot])
		.fetch_add(std::llround(mass * x), std::memory_order_relaxed);
	std::atomic_ref<std::int64_t>(_bodyLoss[slot + 1])
		.fetch_add(std::llround(mass * y), std::memory_order_relaxed);
}

// Finds the bodies again. A new body takes the momentum of everything it
// is made of (bodies, their grains' own motion in them, loose particles),
// so nothing is lost when lumps fuse; it keeps the identity, and the
// carried movement, of the old body that gave it the most mass. Every
// particle's velocity is re-expressed in the new frame, and the ones that
// change by an impact's worth (or were loose) wake up.
World &World::labelBodies() {
	PROFILE_ZONE("labelBodies");
	const std::size_t		   count = _particles.size();
	const std::size_t		   oldCount = _bodies.size() + 1;
	std::vector<std::uint16_t> old(count);
	std::vector<float>		   density(_materials.size());
	for (std::size_t m = 0; m < density.size(); ++m)
		density[m] = _materials.at(m).getProperties().density;
	// Fixed index slices summed in order (as in gatherBodies): the same
	// result with any thread count.
	const std::size_t slices = oldCount <= 257 && count > 65536 ? 64 : 1;
	std::vector<std::vector<double>> oldParts(slices);
	{
		const long jobs = static_cast<long>(slices);
#pragma omp parallel for schedule(static, 1) if (slices > 1)
		for (long sl = 0; sl < jobs; ++sl) {
			std::vector<double> &part = oldParts[static_cast<std::size_t>(sl)];
			part.assign(3 * oldCount, 0.0);
			const std::size_t from = count * static_cast<std::size_t>(sl) / slices;
			const std::size_t to = count * static_cast<std::size_t>(sl + 1) / slices;
			for (std::size_t i = from; i < to; ++i) {
				Particle &particle = _particles[i];
				const std::uint16_t was =
					particle.body <= _bodies.size() ? particle.body : 0;
				old[i] = was;
				particle.body = 0;
				if (was == 0) continue;
				const double mass = density[particle.material];
				part[3 * was] += mass;
				part[3 * was + 1] += mass * (particle.x + particle.offsetX);
				part[3 * was + 2] += mass * (particle.y + particle.offsetY);
			}
		}
	}
	std::vector<double> oldMass(oldCount, 0.0);
	std::vector<double> oldX(oldCount, 0.0);
	std::vector<double> oldY(oldCount, 0.0);
	for (const std::vector<double> &part : oldParts)
		for (std::size_t b = 1; b < oldCount; ++b) {
			oldMass[b] += part[3 * b];
			oldX[b] += part[3 * b + 1];
			oldY[b] += part[3 * b + 2];
		}
	// Per material: is it a gas (never in a body)?
	std::vector<std::uint8_t> gas(_materials.size());
	for (std::size_t m = 0; m < gas.size(); ++m)
		gas[m] = _materials.at(m).getKind() == Substance::Kind::Gas;
	const bool		   fixed = isFixed();
	const std::int32_t width = static_cast<std::int32_t>(_config.width);
	const std::int32_t height = static_cast<std::int32_t>(_config.height);
	// 1. Inside each chunk, in parallel: a flood fill over the chunk's own
	//    cells gives every solid or liquid a root (the first cell of its
	//    piece). Chunks only write their own particles' entries.
	constexpr std::uint32_t	   unset = 0xFFFFFFFFu;
	std::vector<std::uint32_t> root(count, unset);
	const std::vector<Chunk *> chunks = sortedChunks();
	{
		const long jobs = static_cast<long>(chunks.size());
#pragma omp parallel for schedule(dynamic, 1) if (jobs > 1)
		for (long c = 0; c < jobs; ++c) {
			const Chunk			   *chunk = chunks[static_cast<std::size_t>(c)];
			const std::int32_t	   *cells = chunk->cells.data();
			std::vector<std::int32_t> stack;
			for (std::int32_t cell = 0; cell < _size * _size; ++cell) {
				const std::int32_t first = cells[cell];
				if (first < 0) continue;
				const std::size_t start = static_cast<std::size_t>(first);
				if (root[start] != unset || gas[_particles[start].material]) continue;
				const std::uint32_t piece = static_cast<std::uint32_t>(start);
				root[start] = piece;
				stack.assign(1, cell);
				while (!stack.empty()) {
					const std::int32_t at = stack.back();
					stack.pop_back();
					const std::int32_t lx = at & _mask;
					const std::int32_t ly = at >> _shift;
					for (int sy = -_bodyReach; sy <= _bodyReach; ++sy) {
						const std::int32_t y = ly + sy;
						if (y < 0 || y >= _size) continue;
						for (int sx = -_bodyReach; sx <= _bodyReach; ++sx) {
							const std::int32_t x = lx + sx;
							if (x < 0 || x >= _size) continue;
							const std::int32_t other = cells[(y << _shift) | x];
							if (other < 0) continue;
							const std::size_t next = static_cast<std::size_t>(other);
							if (root[next] != unset || gas[_particles[next].material])
								continue;
							root[next] = piece;
							stack.push_back((y << _shift) | x);
						}
					}
				}
			}
		}
	}
	// 2. Across chunk borders and world edges (edge rules, wrapping):
	//    each chunk lists the pairs of pieces its border cells connect, in
	//    parallel (roots are only read here); then the pairs are joined
	//    with a union-find, the smaller index winning, so the order pairs
	//    come in doesn't matter.
	const auto find = [&root](std::uint32_t i) {
		while (root[i] != i) {
			root[i] = root[root[i]];
			i = root[i];
		}
		return i;
	};
	std::vector<std::vector<std::pair<std::uint32_t, std::uint32_t>>> links(
		chunks.size());
	{
		const long jobs = static_cast<long>(chunks.size());
#pragma omp parallel for schedule(dynamic, 1) if (jobs > 1)
		for (long c = 0; c < jobs; ++c) {
			const Chunk *chunk = chunks[static_cast<std::size_t>(c)];
			auto		&out = links[static_cast<std::size_t>(c)];
			const Chunk *around[3][3];
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
					around[dy + 1][dx + 1] =
						findChunk(chunk->chunkX + dx, chunk->chunkY + dy);
			const std::int32_t originX = chunk->chunkX << _shift;
			const std::int32_t originY = chunk->chunkY << _shift;
			for (std::int32_t ly = 0; ly < _size; ++ly) {
				const bool rowEdge = ly < _bodyReach || ly >= _size - _bodyReach;
				for (std::int32_t lx = 0; lx < _size; ++lx) {
					const std::int32_t index = chunk->cells[(ly << _shift) | lx];
					if (index < 0) continue;
					const std::uint32_t mine = root[static_cast<std::size_t>(index)];
					if (mine == unset) continue;
					const std::int32_t wx = originX + lx;
					const std::int32_t wy = originY + ly;
					const bool		   worldEdge =
						fixed && (wx < _bodyReach || wx >= width - _bodyReach ||
								  wy < _bodyReach || wy >= height - _bodyReach);
					if (!rowEdge && !worldEdge && lx >= _bodyReach &&
						lx < _size - _bodyReach)
						continue;
					for (int sy = -_bodyReach; sy <= _bodyReach; ++sy)
						for (int sx = -_bodyReach; sx <= _bodyReach; ++sx) {
							const std::int32_t x = lx + sx;
							const std::int32_t y = ly + sy;
							const bool		   inChunk =
								x >= 0 && x < _size && y >= 0 && y < _size;
							const bool inWorld =
								!fixed || (wx + sx >= 0 && wx + sx < width &&
										   wy + sy >= 0 && wy + sy < height);
							if (inChunk && inWorld) continue; // step 1 did these
							std::int32_t other = -1;
							if (inWorld) {
								const Chunk *near =
									around[y < 0 ? 0 : (y >= _size ? 2 : 1)]
										  [x < 0 ? 0 : (x >= _size ? 2 : 1)];
								if (near == nullptr) continue;
								other = near->cells[((y & _mask) << _shift) | (x & _mask)];
							} else {
								const Target target = edges(wx + sx, wy + sy);
								if (target.cell != Cell::Free) continue;
								const Chunk *near =
									findChunk(target.x >> _shift, target.y >> _shift);
								if (near == nullptr) continue;
								other = near->cells[local(target.x, target.y)];
							}
							if (other < 0) continue;
							const std::uint32_t theirs = root[static_cast<std::size_t>(other)];
							if (theirs == unset || theirs == mine) continue;
							const std::pair<std::uint32_t, std::uint32_t> link(
								std::min(mine, theirs), std::max(mine, theirs));
							if (out.empty() || out.back() != link) out.push_back(link);
						}
				}
			}
		}
	}
	for (const auto &list : links)
		for (const auto &[first, second] : list) {
			const std::uint32_t a = find(first);
			const std::uint32_t b = find(second);
			if (a != b) root[std::max(a, b)] = std::min(a, b);
		}
	// 3. Components, numbered in the order their first cell is met (sorted
	//    chunks, then cells), as the old flood fill numbered them.
	//    top: each particle's final piece (read-only walks, no writes).
	std::vector<std::uint32_t> top(count, unset);
	const long				   chunkJobs = static_cast<long>(chunks.size());
#pragma omp parallel for schedule(dynamic, 1) if (chunkJobs > 1)
	for (long c = 0; c < chunkJobs; ++c)
		for (const std::int32_t cell : chunks[static_cast<std::size_t>(c)]->cells) {
			if (cell < 0) continue;
			const std::size_t index = static_cast<std::size_t>(cell);
			std::uint32_t	  r = root[index];
			if (r == unset) continue;
			while (root[r] != r) r = root[r];
			top[index] = r;
		}
	//    Each chunk lists its pieces in the order it first meets them, with
	//    how many cells each has there; walking the chunks in order then
	//    numbers the pieces as a serial scan would, without atomics.
	struct Seen {
		std::uint32_t top;
		std::uint32_t cells;
	};
	std::vector<std::vector<Seen>> seen(chunks.size());
#pragma omp parallel for schedule(dynamic, 1) if (chunkJobs > 1)
	for (long c = 0; c < chunkJobs; ++c) {
		std::vector<Seen> &list = seen[static_cast<std::size_t>(c)];
		std::size_t		   last = 0;
		for (const std::int32_t cell : chunks[static_cast<std::size_t>(c)]->cells) {
			if (cell < 0) continue;
			const std::uint32_t t = top[static_cast<std::size_t>(cell)];
			if (t == unset) continue;
			if (last < list.size() && list[last].top == t) {
				++list[last].cells;
				continue;
			}
			last = 0;
			while (last < list.size() && list[last].top != t) ++last;
			if (last == list.size()) list.push_back(Seen{t, 0});
			++list[last].cells;
		}
	}
	std::vector<std::uint32_t> slot(count, unset);
	std::vector<std::uint32_t> size;
	for (const std::vector<Seen> &list : seen)
		for (const Seen &piece : list) {
			if (slot[piece.top] == unset) {
				slot[piece.top] = static_cast<std::uint32_t>(size.size());
				size.push_back(0);
			}
			size[slot[piece.top]] += piece.cells;
		}
	const std::uint32_t components = static_cast<std::uint32_t>(size.size());
	//    Which components become bodies, in component order.
	std::vector<std::uint16_t> bodyOf(components, 0);
	std::size_t				   bodyCount = 0;
	for (std::uint32_t k = 0; k < components; ++k)
		if (size[k] >= _bodyMinCells && bodyCount < _maxBodies)
			bodyOf[k] = static_cast<std::uint16_t>(++bodyCount);
	const auto newBody = [&](std::size_t i) -> std::uint16_t {
		return top[i] == unset ? 0 : bodyOf[slot[top[i]]];
	};
	// 4. Each body's mass, centre, momentum and how much of each old body
	//    it took, over fixed index slices summed in order.
	const std::size_t fields = 5 + oldCount; // mass, x, y, px, py, shares
	const std::size_t sumSlices =
		bodyCount * fields <= 65536 && count > 65536 ? 64 : 1;
	std::vector<std::vector<double>> sums(sumSlices);
	{
		const long jobs = static_cast<long>(sumSlices);
#pragma omp parallel for schedule(static, 1) if (sumSlices > 1)
		for (long sl = 0; sl < jobs; ++sl) {
			std::vector<double> &part = sums[static_cast<std::size_t>(sl)];
			part.assign(bodyCount * fields, 0.0);
			const std::size_t from = count * static_cast<std::size_t>(sl) / sumSlices;
			const std::size_t to = count * static_cast<std::size_t>(sl + 1) / sumSlices;
			for (std::size_t i = from; i < to; ++i) {
				const std::uint16_t id = newBody(i);
				if (id == 0) continue;
				const Particle &particle = _particles[i];
				const double	mass = density[particle.material];
				double		   *row = part.data() + (id - 1u) * fields;
				row[0] += mass;
				row[1] += mass * (particle.x + particle.offsetX);
				row[2] += mass * (particle.y + particle.offsetY);
				row[3] += mass * particle.velocityX;
				row[4] += mass * particle.velocityY;
				if (old[i] != 0) {
					const Body &was = _bodies[old[i] - 1u];
					row[3] += mass * was.velocityX;
					row[4] += mass * was.velocityY;
					row[5 + old[i]] += mass;
				}
			}
		}
	}
	std::vector<Body> bodies(bodyCount);
	for (std::size_t b = 0; b < bodyCount; ++b) {
		Body			   &body = bodies[b];
		std::vector<double> row(fields, 0.0);
		for (const std::vector<double> &part : sums)
			for (std::size_t f = 0; f < fields; ++f) row[f] += part[b * fields + f];
		body.mass = row[0];
		// The old body that gave it the most mass (the lower id on a tie).
		std::uint16_t identity = 0;
		for (std::size_t o = 1; o < oldCount; ++o)
			if (row[5 + o] > 0.0 && (identity == 0 || row[5 + o] > row[5 + identity]))
				identity = static_cast<std::uint16_t>(o);
		if (body.mass > 0.0) {
			body.velocityX = static_cast<float>(row[3] / body.mass);
			body.velocityY = static_cast<float>(row[4] / body.mass);
			body.measuredX = row[1] / body.mass;
			body.measuredY = row[2] / body.mass;
		}
		body.x = body.measuredX;
		body.y = body.measuredY;
		// Only a change of members moves the body, not its material
		// moving around inside it.
		if (identity != 0) {
			const Body &was = _bodies[identity - 1u];
			body.carryX = was.carryX;
			body.carryY = was.carryY;
			body.x = was.x + body.measuredX - oldX[identity] / oldMass[identity];
			body.y = was.y + body.measuredY - oldY[identity] / oldMass[identity];
		}
	}
	// 5. Every particle in the new frame: loose ones keep their old body's
	//    velocity, members are re-expressed in their new body's.
#pragma omp parallel for schedule(static) if (count > 65536)
	for (std::size_t i = 0; i < count; ++i) {
		const std::uint16_t id = newBody(i);
		Particle		   &particle = _particles[i];
		const float fromX = old[i] != 0 ? _bodies[old[i] - 1u].velocityX : 0.0f;
		const float fromY = old[i] != 0 ? _bodies[old[i] - 1u].velocityY : 0.0f;
		if (id == 0) {
			if (old[i] == 0) continue;
			particle.velocityX += fromX;
			particle.velocityY += fromY;
			particle.still = 0;
			continue;
		}
		const Body &body = bodies[id - 1u];
		const float dx = fromX - body.velocityX;
		const float dy = fromY - body.velocityY;
		particle.velocityX += dx;
		particle.velocityY += dy;
		if (old[i] == 0 || std::hypot(dx, dy) > _impactSpeed) particle.still = 0;
		particle.body = id;
	}
	_bodies = std::move(bodies);
	_bodiesLabelled = true;
	_labelTick = _tick;
	if (static_cast<Settings::RenderMode>(_renderMode) ==
		Settings::RenderMode::Body)
		redrawAll();
	return *this;
}

// The Binary preset: the two largest bodies get the speeds of a circular
// orbit around their common centre of mass.
World &World::startOrbit(float g) {
	_pendingOrbit = false;
	if (_bodies.size() < 2) return *this;
	std::vector<std::size_t> order(_bodies.size());
	for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
	std::sort(order.begin(), order.end(), [this](std::size_t a, std::size_t b) {
		return _bodies[a].mass > _bodies[b].mass;
	});
	Body		&first = _bodies[order[0]];
	Body		&second = _bodies[order[1]];
	const double dx = second.x - first.x;
	const double dy = second.y - first.y;
	const double distance = std::hypot(dx, dy);
	const double total = first.mass + second.mass;
	if (distance <= 0.0 || total <= 0.0) return *this;
	const double speed = std::sqrt(g * total / distance);
	const double tx = -dy / distance;
	const double ty = dx / distance;
	first.velocityX = static_cast<float>(-tx * speed * second.mass / total);
	first.velocityY = static_cast<float>(-ty * speed * second.mass / total);
	second.velocityX = static_cast<float>(tx * speed * first.mass / total);
	second.velocityY = static_cast<float>(ty * speed * first.mass / total);
	return *this;
}

// Members, mass and centre of mass of every body, from the pool. A particle
// that turned into gas leaves its body.
World &World::gatherBodies() {
	PROFILE_ZONE("gatherBodies");
	const std::size_t bodyCount = _bodies.size();
	const std::size_t count = _particles.size();
	std::vector<float> density(_materials.size());
	for (std::size_t m = 0; m < density.size(); ++m)
		density[m] = _materials.at(m).getKind() == Substance::Kind::Gas
						 ? -1.0f
						 : _materials.at(m).getProperties().density;
	// A fixed number of index slices, summed in slice order: the same
	// result with any thread count.
	struct Part {
		std::vector<double>					  mass, x, y;
		std::vector<std::vector<std::size_t>> members;
	};
	const std::size_t slices = bodyCount <= 256 && count > 65536 ? 64 : 1;
	std::vector<Part> parts(slices);
	const long		  jobs = static_cast<long>(slices);
#pragma omp parallel for schedule(static, 1) if (slices > 1)
	for (long s = 0; s < jobs; ++s) {
		Part &part = parts[static_cast<std::size_t>(s)];
		part.mass.assign(bodyCount, 0.0);
		part.x.assign(bodyCount, 0.0);
		part.y.assign(bodyCount, 0.0);
		part.members.assign(bodyCount, {});
		const std::size_t from = count * static_cast<std::size_t>(s) / slices;
		const std::size_t to = count * static_cast<std::size_t>(s + 1) / slices;
		for (std::size_t i = from; i < to; ++i) {
			Particle &particle = _particles[i];
			if (particle.body == 0) continue;
			if (particle.body > bodyCount) {
				particle.body = 0;
				continue;
			}
			const std::size_t b = particle.body - 1u;
			const double	  mass = density[particle.material];
			if (mass < 0.0) {
				particle.velocityX += _bodies[b].velocityX;
				particle.velocityY += _bodies[b].velocityY;
				particle.body = 0;
				continue;
			}
			part.mass[b] += mass;
			part.x[b] += mass * (particle.x + particle.offsetX);
			part.y[b] += mass * (particle.y + particle.offsetY);
			part.members[b].push_back(i);
		}
	}
	_members.assign(bodyCount, {});
	for (std::size_t b = 0; b < bodyCount; ++b) {
		Body &body = _bodies[b];
		body.mass = 0.0;
		body.measuredX = 0.0;
		body.measuredY = 0.0;
		std::size_t total = 0;
		for (const Part &part : parts) {
			body.mass += part.mass[b];
			body.measuredX += part.x[b];
			body.measuredY += part.y[b];
			total += part.members[b].size();
		}
		_members[b].reserve(total);
		for (const Part &part : parts)
			_members[b].insert(_members[b].end(), part.members[b].begin(),
							   part.members[b].end());
		body.cells = total;
	}
	const long bodyJobs = static_cast<long>(bodyCount);
#pragma omp parallel for schedule(dynamic, 1) if (bodyJobs > 1)
	for (long j = 0; j < bodyJobs; ++j) {
		Body &body = _bodies[static_cast<std::size_t>(j)];
		if (body.mass <= 0.0) continue;
		body.measuredX /= body.mass;
		body.measuredY /= body.mass;
		double farthest = 0.0;
		for (const std::size_t index : _members[static_cast<std::size_t>(j)]) {
			const Particle &particle = _particles[index];
			const double	dx = particle.x + particle.offsetX - body.measuredX;
			const double	dy = particle.y + particle.offsetY - body.measuredY;
			farthest = std::max(farthest, dx * dx + dy * dy);
		}
		body.radius = static_cast<float>(std::sqrt(farthest));
	}
	return *this;
}

// The pull of every other body's centre of mass and of the attractors, with
// the same softening as the tree. Pairs are summed once each way with the
// same numbers, so the bodies' total momentum doesn't change. Two bodies
// that reach into each other (a ring around a planet, two lumps touching)
// are no points to each other: they skip the pair, and their grains feel
// each other through the field instead.
World &World::pullBodies(const Settings::Gravity &gravity) {
	const double g = gravity.strength;
	const double soft2 =
		static_cast<double>(gravity.softening) * gravity.softening;
	std::vector<double> ax(_bodies.size(), 0.0);
	std::vector<double> ay(_bodies.size(), 0.0);
	for (std::size_t a = 0; a < _bodies.size(); ++a) {
		if (_bodies[a].mass <= 0.0) continue;
		for (std::size_t b = a + 1; b < _bodies.size(); ++b) {
			if (_bodies[b].mass <= 0.0) continue;
			const double dx = _bodies[b].x - _bodies[a].x;
			const double dy = _bodies[b].y - _bodies[a].y;
			const double reach = static_cast<double>(_bodies[a].radius) +
								 _bodies[b].radius;
			if (dx * dx + dy * dy < reach * reach) continue;
			const double d2 = dx * dx + dy * dy + soft2;
			const double k = g / (d2 * std::sqrt(d2));
			ax[a] += k * _bodies[b].mass * dx;
			ay[a] += k * _bodies[b].mass * dy;
			ax[b] -= k * _bodies[a].mass * dx;
			ay[b] -= k * _bodies[a].mass * dy;
		}
		for (const GravityField::Mass &attractor : _attractors) {
			const double dx = attractor.x - _bodies[a].x;
			const double dy = attractor.y - _bodies[a].y;
			const double d2 = dx * dx + dy * dy + soft2;
			const double k = g * attractor.mass / (d2 * std::sqrt(d2));
			ax[a] += k * dx;
			ay[a] += k * dy;
		}
	}
	for (std::size_t a = 0; a < _bodies.size(); ++a) {
		_bodies[a].accelerationX = static_cast<float>(ax[a]);
		_bodies[a].accelerationY = static_cast<float>(ay[a]);
	}
	return *this;
}

World &World::moveBodies(const StepContext &context) {
	PROFILE_ZONE("moveBodies");
	const float				 limit = static_cast<float>(context.maxCells);
	std::vector<std::size_t> dead;
	for (std::size_t b = 0; b < _bodies.size(); ++b) {
		Body &body = _bodies[b];
		if (body.mass <= 0.0) continue;
		body.velocityX += body.accelerationX * context.dt;
		body.velocityY += body.accelerationY * context.dt;
		const float speed =
			std::max(std::abs(body.velocityX), std::abs(body.velocityY)) *
			context.dt;
		if (speed > limit) {
			body.velocityX *= limit / speed;
			body.velocityY *= limit / speed;
		}
		body.carryX += body.velocityX * context.dt;
		body.carryY += body.velocityY * context.dt;
		body.x += body.velocityX * context.dt;
		body.y += body.velocityY * context.dt;
		for (const bool alongX : {true, false}) {
			float	 &carry = alongX ? _bodies[b].carryX : _bodies[b].carryY;
			const int sign = carry > 0.0f ? 1 : -1;
			while (std::abs(carry) >= 1.0f) {
				if (!shiftBody(b, alongX ? sign : 0, alongX ? 0 : sign, dead)) {
					(alongX ? _bodies[b].x : _bodies[b].y) -= carry;
					carry = 0.0f;
					break;
				}
				carry -= static_cast<float>(sign);
			}
		}
	}
	if (!dead.empty()) eraseDead(dead);
	return *this;
}

// Shifts a whole body one cell. Gas and loose particles in the way move to
// the cells the body leaves on the same row (or column), as if they flowed
// around it. Another body in the way is a collision, and so is a wall or a
// row with nowhere for the displaced particles to go.
bool World::shiftBody(std::size_t b, int dx, int dy,
					  std::vector<std::size_t> &dead) {
	const std::uint16_t		  id = static_cast<std::uint16_t>(b + 1);
	std::vector<std::size_t> &members = _members[b];
	struct Spot {
		std::int32_t line;
		std::int32_t along;
		std::size_t	 index;
		std::int32_t x;
		std::int32_t y;
		bool operator<(const Spot &other) const {
			return line != other.line ? line < other.line : along < other.along;
		}
	};
	const auto spot = [dx](std::int32_t x, std::int32_t y, std::size_t index) {
		return dx != 0 ? Spot{y, x, index, x, y} : Spot{x, y, index, x, y};
	};
	const auto memberAt = [this, id](std::int32_t x, std::int32_t y) {
		const Target target = edges(x, y);
		if (target.cell != Cell::Free) return false;
		const Chunk *chunk = findChunk(target.x >> _shift, target.y >> _shift);
		if (chunk == nullptr) return false;
		const std::int32_t index = chunk->cells[local(target.x, target.y)];
		return index >= 0 && _particles[static_cast<std::size_t>(index)].body == id;
	};
	std::vector<Spot>		 displaced;
	std::vector<Spot>		 vacated;
	std::vector<std::size_t> voided;
	std::size_t				 other = _bodies.size();
	bool					 wall = false;
	for (const std::size_t index : members) {
		const Particle &particle = _particles[index];
		const Target	target = edges(particle.x + dx, particle.y + dy);
		if (target.cell == Cell::Blocked) {
			wall = true;
			break;
		}
		if (target.cell == Cell::Void) {
			voided.push_back(index);
		} else if (const Chunk *chunk =
					   findChunk(target.x >> _shift, target.y >> _shift)) {
			const std::int32_t occupant = chunk->cells[local(target.x, target.y)];
			if (occupant >= 0) {
				const Particle &in = _particles[static_cast<std::size_t>(occupant)];
				if (in.body != id) {
					if (in.body != 0 && in.body <= _bodies.size() &&
						!isGasParticle(_materials, in)) {
						other = in.body - 1u;
						break;
					}
					displaced.push_back(spot(target.x, target.y,
											 static_cast<std::size_t>(occupant)));
				}
			}
		} else if (!canCreateChunk()) {
			wall = true;
			break;
		}
		if (!memberAt(particle.x - dx, particle.y - dy))
			vacated.push_back(spot(particle.x, particle.y, index));
	}
	if (other < _bodies.size()) {
		collideBodies(b, other);
		return false;
	}
	std::sort(displaced.begin(), displaced.end());
	std::sort(vacated.begin(), vacated.end());
	std::vector<std::pair<std::size_t, std::size_t>> moves;
	for (std::size_t d = 0, v = 0; d < displaced.size() && !wall; ++d) {
		while (v < vacated.size() && vacated[v].line < displaced[d].line) ++v;
		if (v == vacated.size() || vacated[v].line != displaced[d].line)
			wall = true;
		else
			moves.emplace_back(d, v++);
	}
	for (const std::size_t index : members) {
		if (wall) break;
		const Particle &particle = _particles[index];
		const Target	target = edges(particle.x + dx, particle.y + dy);
		wall = target.cell == Cell::Free &&
			   chunkAt(target.x, target.y, true) == nullptr;
	}
	if (wall) {
		hitWall(b, dx != 0);
		return false;
	}
	for (const Spot &in : displaced) lift(in.x, in.y);
	for (const std::size_t index : members) {
		const Particle &particle = _particles[index];
		lift(particle.x, particle.y);
	}
	for (const std::size_t index : members) {
		const Particle &particle = _particles[index];
		const Target	target = edges(particle.x + dx, particle.y + dy);
		if (target.cell == Cell::Free) drop(index, target.x, target.y);
	}
	for (const auto &[d, v] : moves) {
		drop(displaced[d].index, vacated[v].x, vacated[v].y);
		_particles[displaced[d].index].still = 0;
	}
	if (!voided.empty()) {
		std::sort(voided.begin(), voided.end());
		std::erase_if(members, [&voided](std::size_t index) {
			return std::binary_search(voided.begin(), voided.end(), index);
		});
		for (const std::size_t index : voided) _particles[index].body = 0;
		dead.insert(dead.end(), voided.begin(), voided.end());
	}
	return true;
}

// Perfectly inelastic: both bodies take their common velocity. What each
// loses goes to its particles, which then crumble and splash through the
// falling-sand rules. The next labelling merges the two.
World &World::collideBodies(std::size_t a, std::size_t b) {
	Body		&first = _bodies[a];
	Body		&second = _bodies[b];
	const double total = first.mass + second.mass;
	if (total <= 0.0) return *this;
	const float vx = static_cast<float>(
		(first.mass * first.velocityX + second.mass * second.velocityX) / total);
	const float vy = static_cast<float>(
		(first.mass * first.velocityY + second.mass * second.velocityY) / total);
	const float firstX = first.velocityX - vx, firstY = first.velocityY - vy;
	const float secondX = second.velocityX - vx, secondY = second.velocityY - vy;
	first.velocityX = second.velocityX = vx;
	first.velocityY = second.velocityY = vy;
	impact(a, firstX, firstY);
	return impact(b, secondX, secondY);
}

World &World::hitWall(std::size_t b, bool alongX) {
	Body		&body = _bodies[b];
	const float lost = alongX ? body.velocityX : body.velocityY;
	(alongX ? body.velocityX : body.velocityY) = 0.0f;
	(alongX ? body.carryX : body.carryY) = 0.0f;
	return impact(b, alongX ? lost : 0.0f, alongX ? 0.0f : lost);
}

// The kick is momentum the body already gave up (to the other body or the
// wall), so it is taken off again as the grains hand it back on landing.
World &World::impact(std::size_t b, float dx, float dy) {
	if (std::hypot(dx, dy) < _impactSpeed) return *this;
	for (const std::size_t index : _members[b]) {
		Particle &particle = _particles[index];
		loseMomentum(particle, -dx, -dy);
		particle.velocityX += dx;
		particle.velocityY += dy;
		particle.still = 0;
		findChunk(particle.x >> _shift, particle.y >> _shift)->active = true;
	}
	return *this;
}
