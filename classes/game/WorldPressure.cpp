// Liquid pressure (M11). Part of World, kept in its own file.
//
// With "Fluid model: Forces", the awake liquid cells get a pressure each
// tick that makes the flow incompressible: every liquid particle's velocity
// (its own plus gravity and its M10 force over the tick) is corrected by
// -grad p / rho so that as much liquid leaves each cell as enters it. A
// free surface has p = 0; walls, solids and edges let nothing through.
// Solved particles are marked in _pressured, and the scan then moves them
// by that velocity alone (StepContext::integrated).
//
// Cells are unit squares with p at the centre. The velocity on the face
// between two solved liquid cells is the mean of their predicted
// velocities; on a face to air, gas or an edge that removes particles it
// is the cell's own, with p = 0 beyond; on a face to liquid that isn't
// solved (sleeping) it is the cell's own, with that cell's kept p beyond.
// Faces to walls, solids, Fixed edges and missing chunks carry no flow and
// drop out. A face's 1 / rho is 2 / (rho_a + rho_b), so liquids of
// different density share one solve. Red-black Gauss-Seidel on the global
// (x + y) parity: each colour reads only the other one, so the thread
// count can't change the result.
#include "World.hpp"
#include "Profiler.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <omp.h>

namespace {

// Faces in the order left, right, up, down (-x, +x, -y, +y).
constexpr int faceX[4] = {-1, 1, 0, 0};
constexpr int faceY[4] = {0, 0, -1, 1};

// What the sweep reads per cell: p = (constant + sum coef * p_near) * inv.
// inv is 0 for a cell that isn't solved, so the sweep skips it.
struct PressureCell {
	float coef[4];
	float constant;
	float inv;
	float diag;
	float pad;
};

// What the correction reads per solved cell.
struct PressureRow {
	std::int32_t cell;
	std::int32_t index;
	float		 beta[4];  // face 1 / rho, 0 for a closed face
	float		 fixed[4]; // p beyond an open face that isn't solved
	float		 face[4];  // predicted face velocity along +x or +y
	std::uint8_t solved;   // bit k: face k leads to a solved cell
};

// p across a chunk border, copied into the halo before each sweep.
struct PressureLink {
	const float *from;
	float		*to;
};

} // namespace

// One awake chunk's solve: p with a one-cell halo, (size + 2)^2.
struct PressureWork {
	struct Block {
		Chunk					 *chunk = nullptr;
		std::vector<float>		  p;
		std::vector<PressureCell> cells;
		std::vector<PressureRow>  rows;
		std::vector<PressureLink> links[2]; // by the colour being swept
		float					  residual = 0.0f;
		bool					  active = false;
	};
	std::vector<Block> blocks;
};

float World::pressureAt(std::int32_t x, std::int32_t y) const {
	const Chunk *chunk = findChunk(x >> _shift, y >> _shift);
	if (chunk == nullptr || chunk->pressure.empty()) return 0.0f;
	return chunk->pressure[local(x, y)];
}

int World::getPressureIterations() const noexcept {
	return _pressureIterations;
}

World &World::solvePressureOnly(float dt, const Settings &settings) {
	_sleepEnabled = settings.time.particleSleep;
	_sleepTicks = static_cast<std::uint8_t>(settings.time.sleepTicks);
	const StepContext context = contextFor(dt, settings);
	computeForces(context, settings);
	const auto start = std::chrono::steady_clock::now();
	solvePressure(context, settings);
	_timings.pressure = std::chrono::duration<float, std::milli>(
							std::chrono::steady_clock::now() - start)
							.count();
	return *this;
}

World &World::solvePressure(const StepContext &context,
							const Settings	  &settings) {
	PROFILE_ZONE("solvePressure");
	_pressureIterations = 0;
	if (settings.fluids.getModel() != Settings::FluidModel::Forces) {
		_pressured.clear();
		_predicted.clear();
		_pressureWork.reset();
		return *this;
	}
	_pressured.assign(_particles.size(), 0);
	if (_particles.empty()) return *this;
	_predicted.resize(_particles.size());
	if (!_pressureWork) _pressureWork = std::make_shared<PressureWork>();
	std::vector<PressureWork::Block> &blocks = _pressureWork->blocks;

	const std::size_t		  kinds = _materials.size();
	std::vector<std::uint8_t> liquid(kinds);
	std::vector<std::uint8_t> solid(kinds);
	std::vector<float>		  scale(kinds);
	std::vector<float>		  pair(kinds * kinds); // face 1 / rho
	for (std::size_t m = 0; m < kinds; ++m) {
		const Substance::Properties &p = _materials.at(m).getProperties();
		liquid[m] = p.kind == Substance::Kind::Liquid;
		solid[m] = p.kind == Substance::Kind::Solid;
		scale[m] = p.gravityScale;
		for (std::size_t o = 0; o < kinds; ++o)
			pair[m * kinds + o] =
				2.0f / (std::max(p.density, 1e-3f) +
						std::max(_materials.at(o).getProperties().density, 1e-3f));
	}
	const float		   dt = context.dt;
	const float		   limit = static_cast<float>(context.maxCells) / dt;
	const bool		   sleep = _sleepEnabled;
	const std::uint8_t sleepTicks = _sleepTicks;
	const int		   threads = settings.time.threads >= 1.0f
									 ? static_cast<int>(settings.time.threads)
									 : omp_get_max_threads();
	const bool		   fixed = isFixed();
	const std::int32_t width = static_cast<std::int32_t>(_config.width);
	const std::int32_t height = static_cast<std::int32_t>(_config.height);
	const std::int32_t size = _size;
	const std::int32_t span = size + 2; // halo row length
	const std::int32_t cellCount = size * size;
	const bool		   haveForces = _forces.size() == _particles.size();
	const auto		   solvedIn = [&](const Chunk &chunk, const Particle &q) {
		  return chunk.awake > 0 && liquid[q.material] &&
				 !(sleep && q.still >= sleepTicks);
	};

	std::vector<Chunk *> awake = sortedChunks();
	std::erase_if(awake, [](const Chunk *chunk) { return chunk->awake <= 0; });
	if (blocks.size() < awake.size()) blocks.resize(awake.size());
	const long jobs = static_cast<long>(awake.size());

	// Predicted velocities; buffers for chunks that hold solved liquid.
#pragma omp parallel for schedule(dynamic, 1) num_threads(threads) if (jobs > 1)
	for (long c = 0; c < jobs; ++c) {
		PressureWork::Block &block = blocks[static_cast<std::size_t>(c)];
		Chunk				&chunk = *awake[static_cast<std::size_t>(c)];
		block.chunk = &chunk;
		block.active = false;
		for (std::int32_t cell = 0; cell < cellCount; ++cell) {
			const std::int32_t index = chunk.cells[cell];
			if (index < 0) continue;
			Particle &q = _particles[static_cast<std::size_t>(index)];
			if (!solvedIn(chunk, q)) continue;
			block.active = true;
			const LocalGravity g = localGravity(q, false);
			float			   ax = g.x * scale[q.material];
			float			   ay = g.y * scale[q.material];
			if (haveForces) {
				ax += _forces[static_cast<std::size_t>(index)].x;
				ay += _forces[static_cast<std::size_t>(index)].y;
			}
			_predicted[static_cast<std::size_t>(index)] =
				Force{q.velocityX + ax * dt, q.velocityY + ay * dt};
		}
		if (!block.active) continue;
		if (chunk.pressure.empty())
			chunk.pressure.assign(static_cast<std::size_t>(cellCount), 0.0f);
		block.p.assign(static_cast<std::size_t>(span * span), 0.0f);
		block.cells.assign(static_cast<std::size_t>(cellCount), PressureCell{});
		block.rows.clear();
		block.links[0].clear();
		block.links[1].clear();
	}
	std::size_t active = 0;
	for (long c = 0; c < jobs; ++c)
		if (blocks[static_cast<std::size_t>(c)].active)
			std::swap(blocks[active++], blocks[static_cast<std::size_t>(c)]);
	std::unordered_map<const Chunk *, PressureWork::Block *> blockOf;
	for (std::size_t b = 0; b < active; ++b) blockOf[blocks[b].chunk] = &blocks[b];
	const long solving = static_cast<long>(active);

	// Faces of every solved cell, and links for the ones across a border.
#pragma omp parallel for schedule(dynamic, 1) num_threads(threads) if (solving > 1)
	for (long c = 0; c < solving; ++c) {
		PressureWork::Block &block = blocks[static_cast<std::size_t>(c)];
		const Chunk			&chunk = *block.chunk;
		const Chunk			*around[9];
		for (int j = 0; j < 3; ++j)
			for (int i = 0; i < 3; ++i)
				around[j * 3 + i] =
					findChunk(chunk.chunkX + i - 1, chunk.chunkY + j - 1);
		for (std::int32_t cell = 0; cell < cellCount; ++cell) {
			const std::int32_t lx = cell & _mask;
			const std::int32_t ly = cell >> _shift;
			block.p[static_cast<std::size_t>((ly + 1) * span + lx + 1)] =
				chunk.pressure[static_cast<std::size_t>(cell)];
			const std::int32_t index = chunk.cells[cell];
			if (index < 0) continue;
			const Particle &self = _particles[static_cast<std::size_t>(index)];
			if (!solvedIn(chunk, self)) continue;
			const Force		   own = _predicted[static_cast<std::size_t>(index)];
			const float		  *beta1 = &pair[self.material * kinds];
			const std::int32_t gx0 = (chunk.chunkX << _shift) + lx;
			const std::int32_t gy0 = (chunk.chunkY << _shift) + ly;
			PressureCell	  &sweep = block.cells[static_cast<std::size_t>(cell)];
			PressureRow		   row{};
			row.cell = cell;
			row.index = index;
			const bool inside =
				lx > 0 && ly > 0 && lx < size - 1 && ly < size - 1 &&
				(!fixed || (gx0 > 0 && gy0 > 0 && gx0 < width - 1 &&
							gy0 < height - 1));
			float diag = 0.0f;
			float divergence = 0.0f;
			for (int k = 0; k < 4; ++k) {
				const float	 ownFace = k < 2 ? own.x : own.y;
				std::int32_t gx = gx0 + faceX[k];
				std::int32_t gy = gy0 + faceY[k];
				const Chunk *near = nullptr;
				bool		 open = true;
				if (inside) {
					near = &chunk;
				} else if (!fixed ||
						   (gx >= 0 && gy >= 0 && gx < width && gy < height)) {
					near = around[((gy >> _shift) - chunk.chunkY + 1) * 3 +
								  (gx >> _shift) - chunk.chunkX + 1];
					open = near != nullptr;
				} else {
					const Target target = edges(gx, gy);
					if (target.cell == Cell::Blocked) open = false;
					else if (target.cell == Cell::Free) {
						gx = target.x;
						gy = target.y;
						near = findChunk(gx >> _shift, gy >> _shift);
						open = near != nullptr;
					}
				}
				if (!open) continue;
				float beta = beta1[self.material];
				float faceVelocity = ownFace;
				if (near != nullptr) {
					const std::size_t at = static_cast<std::size_t>(
						inside ? cell + faceX[k] + (faceY[k] << _shift)
							   : ((gy & _mask) << _shift) | (gx & _mask));
					const std::int32_t other = near->cells[at];
					if (other >= 0) {
						const Particle &q =
							_particles[static_cast<std::size_t>(other)];
						if (solid[q.material]) continue;
						if (liquid[q.material]) {
							beta = beta1[q.material];
							if (solvedIn(*near, q)) {
								// A same-colour neighbour (odd wrap) would
								// race; that face is closed instead.
								if (!inside && ((gx + gy) & 1) == ((gx0 + gy0) & 1))
									continue;
								const Force f =
									_predicted[static_cast<std::size_t>(other)];
								faceVelocity = 0.5f * (ownFace + (k < 2 ? f.x : f.y));
								sweep.coef[k] = beta;
								row.solved |= static_cast<std::uint8_t>(1u << k);
								const std::int32_t nx = lx + faceX[k];
								const std::int32_t ny = ly + faceY[k];
								if (!inside && (near != &chunk || nx < 0 || ny < 0 ||
												nx >= size || ny >= size)) {
									const PressureWork::Block *from =
										blockOf.at(near);
									block.links[(gx0 + gy0) & 1].push_back(
										PressureLink{
											&from->p[static_cast<std::size_t>(
												((gy & _mask) + 1) * span +
												(gx & _mask) + 1)],
											&block.p[static_cast<std::size_t>(
												(ny + 1) * span + nx + 1)]});
								}
							} else if (!near->pressure.empty()) {
								row.fixed[k] = near->pressure[at];
							}
						}
					}
				}
				row.beta[k] = beta;
				row.face[k] = faceVelocity;
				diag += beta;
				if (!(row.solved & (1u << k))) sweep.constant += beta * row.fixed[k];
				divergence += (k & 1) ? faceVelocity : -faceVelocity;
			}
			sweep.constant -= divergence / dt;
			sweep.inv = diag > 0.0f ? 1.0f / diag : 0.0f;
			sweep.diag = diag;
			block.rows.push_back(row);
		}
	}

	// Red-black Gauss-Seidel. The residual is the volume a cell would gain
	// or lose this tick, in cells.
	const float volume = dt * dt;
	int			iterations = 0;
	bool		done = solving == 0;
#pragma omp parallel num_threads(threads) if (solving > 1)
	while (!done) {
		for (int colour = 0; colour < 2; ++colour) {
#pragma omp for schedule(dynamic, 1)
			for (long c = 0; c < solving; ++c) {
				PressureWork::Block &block = blocks[static_cast<std::size_t>(c)];
				for (const PressureLink &link : block.links[colour])
					*link.to = *link.from;
				float			   *p = block.p.data();
				const PressureCell *cells = block.cells.data();
				float				worst = colour ? block.residual : 0.0f;
				for (std::int32_t ly = 0; ly < size; ++ly) {
					float			   *row = p + (ly + 1) * span + 1;
					const PressureCell *cellRow = cells + ly * size;
					for (std::int32_t lx = (ly + colour) & 1; lx < size; lx += 2) {
						const PressureCell &cell = cellRow[lx];
						if (cell.inv == 0.0f) continue;
						float *at = row + lx;
						const float sum = cell.constant + cell.coef[0] * at[-1] +
										  cell.coef[1] * at[1] +
										  cell.coef[2] * at[-span] +
										  cell.coef[3] * at[span];
						const float next = sum * cell.inv;
						worst = std::max(worst, std::fabs(next - *at) * cell.diag);
						*at = next;
					}
				}
				block.residual = worst;
			}
		}
#pragma omp single
		{
			float worst = 0.0f;
			for (long c = 0; c < solving; ++c)
				worst = std::max(worst, blocks[static_cast<std::size_t>(c)].residual);
			++iterations;
			done = worst * volume < _pressureTolerance ||
				   iterations >= _pressureCap;
		}
	}
	_pressureIterations = iterations;

	// Correct the face velocities by the pressure step; a cell takes the
	// mean of its two faces on each axis, capped at the speed limit.
#pragma omp parallel for schedule(dynamic, 1) num_threads(threads) if (solving > 1)
	for (long c = 0; c < solving; ++c) {
		PressureWork::Block &block = blocks[static_cast<std::size_t>(c)];
		for (const PressureLink &link : block.links[0]) *link.to = *link.from;
		for (const PressureLink &link : block.links[1]) *link.to = *link.from;
	}
#pragma omp parallel for schedule(dynamic, 1) num_threads(threads) if (solving > 1)
	for (long c = 0; c < solving; ++c) {
		PressureWork::Block &block = blocks[static_cast<std::size_t>(c)];
		for (const PressureRow &row : block.rows) {
			const float *at = &block.p[static_cast<std::size_t>(
				((row.cell >> _shift) + 1) * span + (row.cell & _mask) + 1)];
			const std::int32_t step[4] = {-1, 1, -span, span};
			float			   u[4];
			for (int k = 0; k < 4; ++k) {
				const float beyond =
					(row.solved >> k) & 1u ? at[step[k]] : row.fixed[k];
				const float rise = (k & 1) ? beyond - *at : *at - beyond;
				u[k] = row.face[k] - dt * row.beta[k] * rise;
			}
			float		vx = 0.5f * (u[0] + u[1]);
			float		vy = 0.5f * (u[2] + u[3]);
			const float speed2 = vx * vx + vy * vy;
			if (speed2 > limit * limit) {
				const float cut = limit / std::sqrt(speed2);
				vx *= cut;
				vy *= cut;
			}
			Particle &q = _particles[static_cast<std::size_t>(row.index)];
			q.velocityX = vx;
			q.velocityY = vy;
			_pressured[static_cast<std::size_t>(row.index)] = 1;
			block.chunk->pressure[static_cast<std::size_t>(row.cell)] = *at;
		}
	}
	return *this;
}
