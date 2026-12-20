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
#include <chrono>
#include <cmath>
#include <string>
#include <omp.h>

const std::vector<World::Force> &World::getForces() const noexcept {
	return _forces;
}

World &World::setFluidEvaluator(FluidEvaluator *evaluator) noexcept {
	_fluidEvaluator = evaluator;
	return *this;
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
	const auto start = std::chrono::steady_clock::now();

	// The force cap (0 = none) limits each particle's neighbour force.
	const auto capForces = [&]() {
		const float cap = settings.fluids.forceCap;
		if (cap <= 0.0f) return;
		for (Force &force : _forces) {
			const float size2 = force.x * force.x + force.y * force.y;
			if (size2 <= cap * cap) continue;
			const float scale = cap / std::sqrt(size2);
			force.x *= scale;
			force.y *= scale;
		}
	};
	// GPU (M13): Auto above a particle count, or when chosen; compare mode
	// runs both and keeps the CPU result.
	std::size_t awakeFluid = 0;
	for (const Chunk *chunk : chunks)
		for (const std::int32_t cell : chunk->cells)
			if (cell >= 0) {
				const Particle &p = _particles[static_cast<std::size_t>(cell)];
				awakeFluid += t.fluid[p.material] && !(sleep && p.still >= sleepTicks);
			}
	_compute.fluidsParticles = awakeFluid;
	_compute.fluidsGpu = false;
	_compute.fluidsCompare = 0.0f;
	_compute.fluidsReason = "CPU";
	bool wantGpu = false;
	switch (_computeModes.getFluids()) {
	case Settings::Compute::Cpu:
		_compute.fluidsReason = "CPU (chosen)";
		break;
	case Settings::Compute::Gpu:
		wantGpu = true;
		break;
	case Settings::Compute::Auto:
		wantGpu = _fluidEvaluator != nullptr && awakeFluid >= _gpuMinFluid;
		if (!wantGpu)
			_compute.fluidsReason =
				_fluidEvaluator == nullptr
					? "CPU (auto: no GPU compute)"
					: "CPU (auto: under " + std::to_string(_gpuMinFluid) +
						  " particles)";
		break;
	}
	if (wantGpu && _fluidEvaluator == nullptr)
		_compute.fluidsReason = "CPU (GPU unavailable)";
	std::vector<Force> gpuForces;
	bool			   gpuDone = false;
	if ((wantGpu || _computeModes.compareFluids) && _fluidEvaluator != nullptr &&
		awakeFluid > 0) {
		FluidEvaluator::ForceJob job;
		job.size = _size;
		job.chunks = static_cast<int>(jobs);
		job.reach = reach;
		job.invDt = invDt;
		job.materials = static_cast<std::uint32_t>(n);
		for (std::size_t a = 0; a < n; ++a) {
			job.materialTable.push_back(t.fluid[a] ? 1.0f : 0.0f);
			job.materialTable.push_back(t.liquid[a] ? 1.0f : 0.0f);
			job.materialTable.push_back(t.mass[a]);
			job.materialTable.push_back(t.repulsion[a]);
		}
		for (std::size_t k = 0; k < n * n; ++k) {
			job.pairTable.push_back(t.cohesion[k]);
			job.pairTable.push_back(t.range[k]);
			job.pairTable.push_back(t.apart[k]);
			job.pairTable.push_back(t.viscosity[k]);
		}
		std::vector<std::int32_t> compact(_particles.size(), -1);
		std::vector<std::int32_t> original;
		const auto				  slot = [&](std::int32_t index) {
			 std::int32_t &c = compact[static_cast<std::size_t>(index)];
			 if (c < 0) {
				 c = static_cast<std::int32_t>(original.size());
				 original.push_back(index);
				 const Particle &p = _particles[static_cast<std::size_t>(index)];
				 job.offset.push_back(p.offsetX);
				 job.offset.push_back(p.offsetY);
				 job.velocity.push_back(p.velocityX);
				 job.velocity.push_back(p.velocityY);
				 job.material.push_back(p.material);
			 }
			 return c;
		};
		const std::int32_t padded = _size + 2 * reach;
		job.cells.reserve(static_cast<std::size_t>(jobs * padded * padded));
		job.self.reserve(static_cast<std::size_t>(jobs * _size * _size));
		for (const Chunk *chunk : chunks) {
			const std::int32_t originX = chunk->chunkX << _shift;
			const std::int32_t originY = chunk->chunkY << _shift;
			for (std::int32_t py = -reach; py < _size + reach; ++py)
				for (std::int32_t px = -reach; px < _size + reach; ++px) {
					const std::int32_t gx = originX + px;
					const std::int32_t gy = originY + py;
					std::int32_t	   code = -1;
					const bool inWorld =
						!fixed || (gx >= 0 && gy >= 0 && gx < width && gy < height);
					if (inWorld && px >= 0 && py >= 0 && px < _size && py < _size) {
						code = chunk->cells[(py << _shift) | px];
					} else if (inWorld) {
						const Chunk *near = findChunk(gx >> _shift, gy >> _shift);
						code = near != nullptr ? near->cells[local(gx, gy)] : -1;
					} else {
						const Target target = edges(gx, gy);
						if (target.cell == Cell::Blocked)
							code = -2;
						else if (target.cell == Cell::Free) {
							const Chunk *near =
								findChunk(target.x >> _shift, target.y >> _shift);
							code = near != nullptr ? near->cells[local(target.x, target.y)]
												   : -1;
						}
					}
					job.cells.push_back(code >= 0 ? slot(code) : code);
				}
			for (std::int32_t cell = 0; cell < _size * _size; ++cell) {
				const std::int32_t index = chunk->cells[cell];
				std::int32_t	   self = -1;
				if (index >= 0) {
					const Particle &p = _particles[static_cast<std::size_t>(index)];
					if (t.fluid[p.material] && !(sleep && p.still >= sleepTicks))
						self = slot(index);
				}
				job.self.push_back(self);
			}
		}
		std::vector<float> out;
		std::string		   reason;
		gpuDone = _fluidEvaluator->forces(job, out, reason);
		if (gpuDone) {
			gpuForces.assign(_particles.size(), Force{});
			for (std::size_t c = 0; c < original.size(); ++c)
				gpuForces[static_cast<std::size_t>(original[c])] =
					Force{out[2 * c], out[2 * c + 1]};
			if (wantGpu) {
				_compute.fluidsGpu = true;
				_compute.fluidsReason = _computeModes.compareFluids
											? "GPU (compare: CPU result kept)"
											: "GPU";
			}
		} else if (wantGpu) {
			_compute.fluidsReason = "CPU (GPU failed: " + reason + ")";
		}
	}
	if (gpuDone && !_computeModes.compareFluids) {
		_forces = std::move(gpuForces);
		capForces();
		_compute.fluidsMs = std::chrono::duration<float, std::milli>(
								std::chrono::steady_clock::now() - start)
								.count();
		return *this;
	}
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
	// Compare mode: the largest CPU/GPU difference relative to the RMS
	// force, and the share of particles differing by more than 0.1% of it.
	// The force law jumps at one cell (cohesion starts at full strength),
	// so a neighbour within rounding of one cell may take the other branch
	// on the GPU: a few isolated outliers are expected, a share isn't.
	if (gpuDone && _computeModes.compareFluids) {
		double					 rms = 0.0, worst = 0.0;
		std::vector<double>		 gaps(_forces.size());
		for (std::size_t i = 0; i < _forces.size(); ++i) {
			rms += _forces[i].x * _forces[i].x + _forces[i].y * _forces[i].y;
			const double dx = _forces[i].x - gpuForces[i].x;
			const double dy = _forces[i].y - gpuForces[i].y;
			gaps[i] = dx * dx + dy * dy;
			worst = std::max(worst, gaps[i]);
		}
		rms = std::sqrt(rms / std::max<std::size_t>(1, _forces.size()));
		std::size_t off = 0;
		for (const double gap : gaps) off += rms > 0.0 && std::sqrt(gap) > 1e-3 * rms;
		_compute.fluidsCompare =
			rms > 0.0 ? static_cast<float>(std::sqrt(worst) / rms) : 0.0f;
		_compute.fluidsMismatch =
			awakeFluid > 0 ? static_cast<float>(off) / awakeFluid : 0.0f;
	}
	capForces();
	_compute.fluidsMs = std::chrono::duration<float, std::milli>(
							std::chrono::steady_clock::now() - start)
							.count();
	return *this;
}
