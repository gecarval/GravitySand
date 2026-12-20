// Neighbour forces (M10). Part of World, kept in its own file.
//
// With "Fluid model: Forces", every awake liquid or gas particle sums the
// forces from the occupied cells within `fluids.radius` before the scan:
// repulsion below one cell, a weak cohesion out to the material's `range`,
// scaled by the materials' `mix`; solids, walls and edges only repel. An
// awake liquid also has its velocity blended toward its liquid neighbours'
// by `viscosity` (M11). The pass only reads the grid and writes _forces,
// in parallel over chunks.
#include "World.hpp"
#include "Profiler.hpp"

#include <algorithm>
#include <cmath>
#include <omp.h>

const std::vector<World::Force> &World::getForces() const noexcept {
	return _forces;
}

namespace {

// Per-material values the force loop reads, built once per pass. Pair
// tables are n x n, indexed [own * n + other].
struct ForceTables {
	std::size_t				  count = 0;
	std::vector<std::uint8_t> fluid;
	std::vector<std::uint8_t> liquid;
	std::vector<float>		  mass; // density, one cell's worth
	std::vector<float>		  repulsion;
	std::vector<float>		  cohesion; // min(cohesion) * mix
	std::vector<float>		  range;	// min(range)
	std::vector<float>		  apart;	// own repulsion * (1 - mix)
	std::vector<float>		  viscosity; // min(viscosity) * mix, 0..1
};

ForceTables buildTables(const MaterialRegistry &materials) {
	ForceTables		  t;
	const std::size_t n = materials.size();
	t.count = n;
	t.fluid.resize(n);
	t.liquid.resize(n);
	t.mass.resize(n);
	t.viscosity.resize(n * n);
	t.repulsion.resize(n);
	t.cohesion.resize(n * n);
	t.range.resize(n * n);
	t.apart.resize(n * n);
	for (std::size_t a = 0; a < n; ++a) {
		t.fluid[a] = materials.at(a).getKind() != Substance::Kind::Solid;
		t.liquid[a] = materials.at(a).getKind() == Substance::Kind::Liquid;
		t.mass[a] = std::max(0.0f, materials.at(a).getProperties().density);
		t.repulsion[a] = std::max(0.0f, materials.at(a).getProperties().repulsion);
	}
	for (std::size_t a = 0; a < n; ++a)
		for (std::size_t b = 0; b < n; ++b) {
			const Substance::Properties &pa = materials.at(a).getProperties();
			const Substance::Properties &pb = materials.at(b).getProperties();
			const float mix = std::clamp(materials.mix(a, b), 0.0f, 1.0f);
			t.cohesion[a * n + b] =
				std::max(0.0f, std::min(pa.cohesion, pb.cohesion)) * mix;
			t.range[a * n + b] = std::min(pa.range, pb.range);
			t.apart[a * n + b] = t.repulsion[a] * (1.0f - mix);
			t.viscosity[a * n + b] =
				t.liquid[a] && t.liquid[b]
					? std::clamp(std::min(pa.viscosity, pb.viscosity), 0.0f,
								 1.0f) *
						  mix
					: 0.0f;
		}
	return t;
}

} // namespace

// Force on a particle at relative offset (rx, ry) from a neighbour, per
// unit of (rx, ry) / r. Below one cell the own repulsion pushes, (1 - r)
// strong; from 1 to `range` the pair cohesion pulls, falling linearly to
// zero at `range`; a pair with mix < 1 also pushes (1 - r / range) strong.
// Solids, walls and edges only push.
//
// Viscosity: a liquid's acceleration also gets
// sum_j m_j k_ab (v_j - v) / ((m_a + sum_j m_j) dt) over its liquid
// neighbours j, k_ab = min(viscosity) * mix. It is k times the gap to the
// mass-weighted mean velocity of the particle and its neighbours, so one
// tick closes at most a share k <= 1 of it and two particles meet at
// their mean instead of swapping velocities. The smaller viscosity keeps
// water thin next to lava, and mix 0 (oil on water) lets layers slide.
World &World::computeForces(const StepContext &context,
							const Settings	  &settings) {
	PROFILE_ZONE("computeForces");
	if (settings.fluids.getModel() != Settings::FluidModel::Forces) {
		_forces.clear();
		return *this;
	}
	_forces.assign(_particles.size(), Force{});
	if (_particles.empty()) return *this;
	const ForceTables t = buildTables(_materials);
	const float		  invDt = context.dt > 0.0f ? 1.0f / context.dt : 0.0f;
	const std::size_t n = t.count;
	const int		  reach =
		  std::clamp(static_cast<int>(std::lround(settings.fluids.radius)), 1,
				   std::min(8, _size));
	const bool		   sleep = _sleepEnabled;
	const std::uint8_t sleepTicks = _sleepTicks;
	const int		   threads = settings.time.threads >= 1.0f
									 ? static_cast<int>(settings.time.threads)
									 : omp_get_max_threads();
	const bool			 fixed = isFixed();
	const std::int32_t	 width = static_cast<std::int32_t>(_config.width);
	const std::int32_t	 height = static_cast<std::int32_t>(_config.height);
	std::vector<Chunk *> chunks = sortedChunks();
	std::erase_if(chunks, [](const Chunk *chunk) { return chunk->awake <= 0; });
	const long jobs = static_cast<long>(chunks.size());
#pragma omp parallel for schedule(dynamic, 1) num_threads(threads) if (jobs > 1)
	for (long c = 0; c < jobs; ++c) {
		const Chunk		   &chunk = *chunks[static_cast<std::size_t>(c)];
		const std::int32_t *cells = chunk.cells.data();
		// The 3 x 3 chunks around this one, for reads past its border that
		// no edge rule touches.
		const Chunk *around[9];
		for (int j = 0; j < 3; ++j)
			for (int i = 0; i < 3; ++i)
				around[j * 3 + i] =
					findChunk(chunk.chunkX + i - 1, chunk.chunkY + j - 1);
		for (std::int32_t cell = 0; cell < _size * _size; ++cell) {
			const std::int32_t index = cells[cell];
			if (index < 0) continue;
			const Particle	 &self = _particles[static_cast<std::size_t>(index)];
			const std::size_t a = self.material;
			if (!t.fluid[a] || (sleep && self.still >= sleepTicks)) continue;
			const std::int32_t lx = cell & _mask;
			const std::int32_t ly = cell >> _shift;
			const bool		   inside =
				lx >= reach && ly >= reach && lx < _size - reach &&
				ly < _size - reach &&
				(!fixed || (self.x >= reach && self.y >= reach &&
							self.x < width - reach && self.y < height - reach));
			const float		   push = t.repulsion[a];
			const float	  *cohesion = &t.cohesion[a * n];
			const float	  *range = &t.range[a * n];
			const float	  *apart = &t.apart[a * n];
			const float	  *viscosity = &t.viscosity[a * n];
			const bool		   liquid = t.liquid[a] && invDt > 0.0f;
			float			   fx = 0.0f;
			float			   fy = 0.0f;
			float			   mass = t.mass[a];
			float			   gapX = 0.0f;
			float			   gapY = 0.0f;
			for (int dy = -reach; dy <= reach; ++dy)
				for (int dx = -reach; dx <= reach; ++dx) {
					if (dx == 0 && dy == 0) continue;
					std::int32_t other;
					bool		 wall = false;
					const std::int32_t gx = self.x + dx;
					const std::int32_t gy = self.y + dy;
					if (inside) {
						other = cells[cell + (dy << _shift) + dx];
					} else if (!fixed || (gx >= 0 && gy >= 0 && gx < width &&
										  gy < height)) {
						const Chunk *near =
							around[((gy >> _shift) - chunk.chunkY + 1) * 3 +
								   (gx >> _shift) - chunk.chunkX + 1];
						if (near == nullptr) continue;
						other = near->cells[local(gx, gy)];
					} else {
						const Target target = edges(gx, gy);
						if (target.cell == Cell::Void) continue;
						if (target.cell == Cell::Blocked) {
							wall = true;
							other = -1;
						} else {
							const Chunk *near = findChunk(target.x >> _shift,
														  target.y >> _shift);
							if (near == nullptr) continue;
							other = near->cells[local(target.x, target.y)];
						}
					}
					if (!wall && other < 0) continue;
					// Relative to self; a wall sits at its cell's centre.
					float		  rx = static_cast<float>(dx) - self.offsetX;
					float		  ry = static_cast<float>(dy) - self.offsetY;
					std::size_t b = 0;
					if (wall) {
						rx += 0.5f;
						ry += 0.5f;
					} else {
						const Particle &q =
							_particles[static_cast<std::size_t>(other)];
						rx += q.offsetX;
						ry += q.offsetY;
						b = q.material;
						wall = !t.fluid[b];
						if (liquid && t.liquid[b]) {
							const float m = t.mass[b];
							mass += m;
							gapX += m * viscosity[b] *
									(q.velocityX - self.velocityX);
							gapY += m * viscosity[b] *
									(q.velocityY - self.velocityY);
						}
					}
					const float r2 = rx * rx + ry * ry;
					if (r2 < 1e-12f) continue;
					float scale = 0.0f;
					if (wall) {
						if (r2 >= 1.0f) continue;
						const float r = std::sqrt(r2);
						scale = -push * (1.0f - r) / r;
					} else {
						const float limit = std::max(1.0f, range[b]);
						if (r2 >= limit * limit) continue;
						const float r = std::sqrt(r2);
						if (r < 1.0f)
							scale -= push * (1.0f - r);
						else if (range[b] > 1.0f)
							scale += cohesion[b] * (range[b] - r) /
									 (range[b] - 1.0f);
						if (apart[b] > 0.0f && r < range[b])
							scale -= apart[b] * (1.0f - r / range[b]);
						scale /= r;
					}
					fx += scale * rx;
					fy += scale * ry;
				}
			if (liquid && mass > 0.0f) {
				fx += gapX * invDt / mass;
				fy += gapY * invDt / mass;
			}
			_forces[static_cast<std::size_t>(index)] = Force{fx, fy};
		}
	}
	return *this;
}
