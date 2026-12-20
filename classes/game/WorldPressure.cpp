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
// solved (sleeping or resting) it is the cell's own, with that cell's kept
// p beyond. Faces to walls, solids, Fixed edges and missing chunks carry no
// flow and drop out. A face's 1 / rho is 2 / (rho_a + rho_b), so liquids of
// different density share one solve.
//
// The solve is conjugate gradients preconditioned by one multigrid V-cycle
// per iteration. The levels halve each chunk down to one value per chunk
// (64, 32, 16 = one per 4 x 4 gravity block, 8, 4, 2, 1). A coarse cell's
// residual is the sum of its four children's (restriction), its correction
// is added to all four (prolongation), and its coefficients are the sum of
// the fine faces it crosses (Galerkin), so surface, closed faces and
// per-face rho carry over.
// Each level is smoothed red-black on the global (x + y) parity: each
// colour reads only the other one, sums are added in chunk order, so the
// thread count can't change the result.
//
// A chunk's faces and levels are cached until its cells, or a neighbour's
// that it reads, change (Chunk::pressureVersion). Liquid in a chunk that
// stayed quiet for a while rests: it isn't solved, keeps its p for its
// neighbours, and wakes when its chunk changes.
#include "World.hpp"
#include "Profiler.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <omp.h>

struct PressureWork {
	struct Block;
	// A value across a chunk border (or a wrapping edge), copied into the
	// halo before a sweep reads it.
	struct Link {
		std::int32_t to;   // halo index here
		std::int32_t from; // halo index in the source block
		Block		*source;
		std::int32_t cell; // own cell and face, for the coarser level
		std::int32_t face;
		std::int32_t sourceCell;
	};
	// One multigrid level of a chunk: n x n cells, x with a one-cell halo.
	// A sweep sets x = (b + sum coef * x_near) / diag; bound is the part of
	// diag from faces to a fixed p, weight[c] is 1 / diag on the solved
	// cells of colour c and 0 elsewhere, mask is 1 on solved cells.
	struct Level {
		std::int32_t			  n = 0;
		std::int32_t			  span = 0;
		std::int32_t			  parity = 0; // colour of the first cell
		std::vector<float>		  coef[4];
		std::vector<float>		  diag;
		std::vector<float>		  bound;
		std::vector<float>		  weight[2];
		std::vector<float>		  mask;
		std::vector<std::uint8_t> linked; // bit k: face k reads a link
		std::vector<float>		  x;
		std::vector<float>		  b;
		std::vector<float>		  r;
		std::vector<Link>		  links[2]; // by the colour that reads them
	};
	// A face from a solved cell to liquid that isn't solved: that cell's
	// kept p is the fixed p beyond.
	struct Fixed {
		std::int32_t cell;
		std::int32_t face;
		float		 beta;
		const float *p;
	};
	// A chunk the cached faces read, and its version at the time.
	struct Dep {
		std::int32_t  x;
		std::int32_t  y;
		const Chunk	 *chunk;
		std::uint32_t version;
	};
	struct Block {
		Chunk					 *chunk = nullptr;
		std::vector<std::uint16_t> key;	 // what each cell is, for the cache
		std::vector<std::int32_t>  copy; // cells at the last solve
		std::uint64_t			  layout = 0;
		std::vector<Dep>		  deps;
		std::vector<float>		  beta[4]; // face 1 / rho, 0 when closed
		std::vector<std::uint8_t> solved;  // 1 under a solved particle
		std::vector<Fixed>		  fixed;
		// Unsolved liquid next to a face that now carries flow (x, y pairs):
		// woken after the solve so it joins the next one.
		std::vector<std::int32_t> wake;
		std::vector<float>		  vx; // predicted velocity, with halo
		std::vector<float>		  vy;
		std::vector<float>		  rhs;
		std::vector<float>		  p; // with halo
		std::vector<float>		  d; // with halo
		std::vector<float>		  q;
		std::vector<Level>		  levels;
		double					  dot = 0.0;
		float					  worst = 0.0f;
		float					  start = 0.0f;
		float					  scale = 0.0f;
		bool					  active = false;
		bool					  dirty = true;
		bool					  moved = false; // own cells changed this tick
		bool					  built = false;
	};
	std::unordered_map<const Chunk *, std::unique_ptr<Block>> blocks;
	std::vector<std::unique_ptr<Block>>						 spare;
	std::vector<Block *>									 solving;
	std::uint64_t											 generation = ~0ull;
};

namespace {

using Block = PressureWork::Block;
using Level = PressureWork::Level;
using Link = PressureWork::Link;

// Faces in the order left, right, up, down (-x, +x, -y, +y).
constexpr int faceX[4] = {-1, 1, 0, 0};
constexpr int faceY[4] = {0, 0, -1, 1};
// Symmetric red-black pairs on the coarsest level (one value per chunk).
constexpr int coarseSweeps = 16;
// Quiet ticks before a chunk's liquid rests.
constexpr int quietTicks = 8;
// Coarse corrections are scaled up: summed (Galerkin) coarse faces are
// twice as stiff as the cells they stand for, so the plain correction
// falls short by about half.
constexpr float overCorrect = 1.8f;

template <class Get>
void exchange(Block &block, const std::vector<Link> &links, Get get) {
	float *to = get(block);
	for (const Link &link : links) to[link.to] = get(*link.source)[link.from];
}

// One red-black half-sweep of a colour on one level. The cells of one
// colour only read the other one, so a row updates as one vector.
void sweep(Block &block, int level, int colour) {
	Level &v = block.levels[level];
	exchange(block, v.links[colour],
			 [level](Block &b) { return b.levels[level].x.data(); });
	const std::int32_t n = v.n;
	const std::int32_t span = v.span;
	for (std::int32_t ly = 0; ly < n; ++ly) {
		float		*row = v.x.data() + (ly + 1) * span + 1;
		const float *b = v.b.data() + ly * n;
		const float *c0 = v.coef[0].data() + ly * n;
		const float *c1 = v.coef[1].data() + ly * n;
		const float *c2 = v.coef[2].data() + ly * n;
		const float *c3 = v.coef[3].data() + ly * n;
		const float *w = v.weight[colour].data() + ly * n;
#pragma omp simd
		for (std::int32_t lx = 0; lx < n; ++lx) {
			const float next = (b[lx] + c0[lx] * row[lx - 1] + c1[lx] * row[lx + 1] +
								c2[lx] * row[lx - span] + c3[lx] * row[lx + span]) *
							   w[lx];
			row[lx] = w[lx] != 0.0f ? next : row[lx];
		}
	}
}

// out = b - A x on solved cells (0 elsewhere); the largest |out|.
float residual(const Level &v, const float *x, const float *b, float *out) {
	const std::int32_t n = v.n;
	const std::int32_t span = v.span;
	float			   worst = 0.0f;
	for (std::int32_t ly = 0; ly < n; ++ly) {
		const float *row = x + (ly + 1) * span + 1;
		const std::int32_t at = ly * n;
		const float *c0 = v.coef[0].data() + at;
		const float *c1 = v.coef[1].data() + at;
		const float *c2 = v.coef[2].data() + at;
		const float *c3 = v.coef[3].data() + at;
		const float *diag = v.diag.data() + at;
		const float *mask = v.mask.data() + at;
#pragma omp simd reduction(max : worst)
		for (std::int32_t lx = 0; lx < n; ++lx) {
			const float value =
				mask[lx] * (b[at + lx] - diag[lx] * row[lx] + c0[lx] * row[lx - 1] +
							c1[lx] * row[lx + 1] + c2[lx] * row[lx - span] +
							c3[lx] * row[lx + span]);
			out[at + lx] = value;
			worst = std::max(worst, std::fabs(value));
		}
	}
	return worst;
}

// The residual of level l restricted to level l + 1, whose x is cleared.
void restrictDown(Block &block, int level) {
	Level &f = block.levels[level];
	Level &c = block.levels[level + 1];
	exchange(block, f.links[0],
			 [level](Block &b) { return b.levels[level].x.data(); });
	residual(f, f.x.data(), f.b.data(), f.r.data());
	std::fill(c.x.begin(), c.x.end(), 0.0f);
	for (std::int32_t ly = 0; ly < c.n; ++ly) {
		const float *top = f.r.data() + 2 * ly * f.n;
		const float *bottom = top + f.n;
		float		*to = c.b.data() + ly * c.n;
		for (std::int32_t lx = 0; lx < c.n; ++lx)
			to[lx] = top[2 * lx] + top[2 * lx + 1] + bottom[2 * lx] +
					 bottom[2 * lx + 1];
	}
}

// Level l + 1's correction added to the solved cells of level l.
void prolongUp(Block &block, int level) {
	Level &f = block.levels[level];
	Level &c = block.levels[level + 1];
	for (std::int32_t ly = 0; ly < f.n; ++ly) {
		float		*row = f.x.data() + (ly + 1) * f.span + 1;
		const float *from = c.x.data() + ((ly >> 1) + 1) * c.span + 1;
		const float *mask = f.mask.data() + ly * f.n;
#pragma omp simd
		for (std::int32_t lx = 0; lx < f.n; ++lx)
			row[lx] += overCorrect * mask[lx] * from[lx >> 1];
	}
}

// The largest chunk side (Settings' chunk sizes).
constexpr int maxSide = 256;

// The velocity on each face of a row of cells: the mean of both cells'
// predicted velocities toward a solved cell, the cell's own toward air or
// fixed p, 0 when closed.
void faceRow(const Block &b, std::int32_t ly, float (*u)[maxSide]) {
	const Level		  &v = b.levels[0];
	const std::int32_t n = v.n;
	const std::int32_t span = v.span;
	const std::int32_t at = ly * n;
	const float		  *vx = b.vx.data() + (ly + 1) * span + 1;
	const float		  *vy = b.vy.data() + (ly + 1) * span + 1;
	const float *c0 = v.coef[0].data() + at, *c1 = v.coef[1].data() + at;
	const float *c2 = v.coef[2].data() + at, *c3 = v.coef[3].data() + at;
	const float *o0 = b.beta[0].data() + at, *o1 = b.beta[1].data() + at;
	const float *o2 = b.beta[2].data() + at, *o3 = b.beta[3].data() + at;
#pragma omp simd
	for (std::int32_t lx = 0; lx < n; ++lx) {
		const float x = vx[lx];
		const float y = vy[lx];
		u[0][lx] = c0[lx] != 0.0f ? 0.5f * (x + vx[lx - 1]) : o0[lx] != 0.0f ? x : 0.0f;
		u[1][lx] = c1[lx] != 0.0f ? 0.5f * (x + vx[lx + 1]) : o1[lx] != 0.0f ? x : 0.0f;
		u[2][lx] = c2[lx] != 0.0f ? 0.5f * (y + vy[lx - span]) : o2[lx] != 0.0f ? y : 0.0f;
		u[3][lx] = c3[lx] != 0.0f ? 0.5f * (y + vy[lx + span]) : o3[lx] != 0.0f ? y : 0.0f;
	}
}

void sizeLevel(Level &v, std::int32_t n, std::int32_t chunkX,
			   std::int32_t chunkY) {
	v.n = n;
	v.span = n + 2;
	v.parity = ((chunkX + chunkY) * n) & 1;
	const std::size_t cells = static_cast<std::size_t>(n) * n;
	for (std::vector<float> &coef : v.coef) coef.assign(cells, 0.0f);
	v.diag.assign(cells, 0.0f);
	v.bound.assign(cells, 0.0f);
	v.weight[0].assign(cells, 0.0f);
	v.weight[1].assign(cells, 0.0f);
	v.mask.assign(cells, 0.0f);
	v.linked.assign(cells, 0);
	v.x.assign(static_cast<std::size_t>(v.span) * v.span, 0.0f);
	v.b.assign(cells, 0.0f);
	v.r.assign(cells, 0.0f);
	v.links[0].clear();
	v.links[1].clear();
}

// diag, weights and mask once coef and bound are summed.
void finish(Level &v, const std::vector<std::uint8_t> &occupied) {
	for (std::int32_t i = 0; i < v.n * v.n; ++i) {
		const float diag =
			v.bound[i] + v.coef[0][i] + v.coef[1][i] + v.coef[2][i] + v.coef[3][i];
		const bool solved = occupied[i] && diag > 0.0f;
		const int  colour = ((i % v.n) + (i / v.n) + v.parity) & 1;
		v.diag[i] = diag;
		v.mask[i] = solved ? 1.0f : 0.0f;
		v.weight[colour][i] = solved ? 1.0f / diag : 0.0f;
		v.weight[colour ^ 1][i] = 0.0f;
	}
}

// Level l from level l - 1: each coarse cell sums its children's fixed-p
// faces and the faces it crosses. A crossing to a cell of the same colour
// (an edge that wraps an odd length) can't be swept red-black; it counts
// as a fixed face instead, which keeps the preconditioner symmetric.
void coarsen(Block &block, int level) {
	Level			  &f = block.levels[level - 1];
	Level			  &c = block.levels[level];
	const std::int32_t n = c.n;
	const std::int32_t cx = block.chunk->chunkX;
	const std::int32_t cy = block.chunk->chunkY;
	sizeLevel(c, n, cx, cy);
	std::vector<std::uint8_t> occupied(static_cast<std::size_t>(n) * n, 0);
	for (std::int32_t i = 0; i < f.n * f.n; ++i) {
		if (f.mask[i] == 0.0f) continue;
		const std::int32_t lx = i % f.n;
		const std::int32_t ly = i / f.n;
		const std::int32_t at = (ly >> 1) * n + (lx >> 1);
		occupied[at] = 1;
		c.bound[at] += f.bound[i];
		for (int k = 0; k < 4; ++k) {
			if (f.coef[k][i] == 0.0f || ((f.linked[i] >> k) & 1u)) continue;
			const std::int32_t nx = (lx + faceX[k]) >> 1;
			const std::int32_t ny = (ly + faceY[k]) >> 1;
			if (ny * n + nx != at) c.coef[k][at] += f.coef[k][i];
		}
	}
	std::vector<Link>		  made;
	std::vector<std::int32_t> slot(static_cast<std::size_t>(n) * n * 4, -1);
	for (int colour = 0; colour < 2; ++colour)
		for (const Link &link : f.links[colour]) {
			const std::int32_t i = link.cell;
			const int		   k = link.face;
			const float		   coef = f.coef[k][i];
			const std::int32_t ix = (i % f.n) >> 1;
			const std::int32_t iy = (i / f.n) >> 1;
			const std::int32_t sx = (link.sourceCell % f.n) >> 1;
			const std::int32_t sy = (link.sourceCell / f.n) >> 1;
			const Chunk		  *from = link.source->chunk;
			const std::int32_t at = iy * n + ix;
			const std::int32_t source = sy * n + sx;
			const std::int32_t tx = ix + faceX[k];
			const std::int32_t ty = iy + faceY[k];
			const bool inBlock = tx >= 0 && ty >= 0 && tx < n && ty < n;
			bool	   drop = ((cx * n + ix + cy * n + iy) & 1) ==
							 ((from->chunkX * n + sx + from->chunkY * n + sy) & 1) ||
						 (inBlock && occupied[ty * n + tx]);
			std::int32_t &known = slot[static_cast<std::size_t>(at) * 4 + k];
			if (!drop && known >= 0)
				drop = made[known].source != link.source ||
					   made[known].sourceCell != source;
			if (drop) {
				c.bound[at] += coef;
				continue;
			}
			c.coef[k][at] += coef;
			if (known >= 0) continue;
			known = static_cast<std::int32_t>(made.size());
			c.linked[at] |= static_cast<std::uint8_t>(1u << k);
			made.push_back(Link{(ty + 1) * c.span + tx + 1,
								(sy + 1) * c.span + sx + 1, link.source, at, k,
								source});
		}
	for (const Link &link : made) {
		const std::int32_t lx = link.cell % n;
		const std::int32_t ly = link.cell / n;
		c.links[(lx + ly + c.parity) & 1].push_back(link);
	}
	finish(c, occupied);
}

} // namespace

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
		_pressureWork.reset();
		return *this;
	}
	_pressured.assign(_particles.size(), 0);
	if (!_pressureWork) _pressureWork = std::make_shared<PressureWork>();
	PressureWork &work = *_pressureWork;
	if (work.generation != _generation) {
		work.blocks.clear();
		work.generation = _generation;
	}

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
	const float			dt = context.dt;
	const float			limit = static_cast<float>(context.maxCells) / dt;
	const bool			sleep = _sleepEnabled;
	const std::uint8_t	sleepTicks = _sleepTicks;
	const int			threads = settings.time.threads >= 1.0f
									  ? static_cast<int>(settings.time.threads)
									  : omp_get_max_threads();
	const bool			fixed = isFixed();
	const std::int32_t	width = static_cast<std::int32_t>(_config.width);
	const std::int32_t	height = static_cast<std::int32_t>(_config.height);
	const std::int32_t	size = _size;
	const std::int32_t	span = size + 2; // halo row length
	const std::int32_t	cellCount = size * size;
	const std::size_t	haloCells = static_cast<std::size_t>(span) * span;
	const std::uint64_t layout = _layout;
	const bool			haveForces = _forces.size() == _particles.size();
	const float			uniformX = _uniformOn ? _uniformX : 0.0f;
	const float			uniformY = _uniformOn ? _uniformY : 0.0f;
	const auto			solvedIn = [&](const Chunk &chunk, const Particle &q) {
		 return chunk.awake > 0 && !chunk.pressureRest && liquid[q.material] &&
				!(sleep && q.still >= sleepTicks);
	};
	const auto halo = [span](std::int32_t lx, std::int32_t ly) {
		return (ly + 1) * span + lx + 1;
	};
	int levels = 1;
	while ((size >> levels) >= 1) ++levels;

	// Chunks that fell asleep drop their buffers; their liquid turns into a
	// fixed boundary, so their neighbours rebuild.
	std::vector<Chunk *> awake = sortedChunks();
	for (Chunk *chunk : awake) {
		const bool live = chunk->awake > 0;
		if (live == chunk->pressureLive) continue;
		chunk->pressureLive = live;
		++chunk->pressureVersion;
		if (live) continue;
		chunk->pressureRest = false;
		chunk->pressureQuiet = 0;
		const auto found = work.blocks.find(chunk);
		if (found == work.blocks.end()) continue;
		work.spare.push_back(std::move(found->second));
		work.blocks.erase(found);
	}
	std::erase_if(awake, [](const Chunk *chunk) { return chunk->awake <= 0; });
	std::vector<Block *> blocks(awake.size());
	for (std::size_t c = 0; c < awake.size(); ++c) {
		std::unique_ptr<Block> &slot = work.blocks[awake[c]];
		if (!slot) {
			if (!work.spare.empty()) {
				slot = std::move(work.spare.back());
				work.spare.pop_back();
			} else {
				slot = std::make_unique<Block>();
			}
			slot->chunk = awake[c];
			slot->key.clear();
			slot->copy.clear();
			slot->built = false;
		}
		blocks[c] = slot.get();
	}
	const long jobs = static_cast<long>(blocks.size());

	// Rest or wake; predicted velocities (own + gravity and force over the
	// tick); what each cell is, to tell whether the cached faces still hold.
#pragma omp parallel for schedule(dynamic, 1) num_threads(threads) if (jobs > 1)
	for (long c = 0; c < jobs; ++c) {
		Block &block = *blocks[static_cast<std::size_t>(c)];
		Chunk &chunk = *block.chunk;
		block.active = false;
		if (chunk.pressureQuiet >= quietTicks && !chunk.changed &&
			block.layout == layout && block.copy.size() == chunk.cells.size() &&
			std::memcmp(block.copy.data(), chunk.cells.data(),
						block.copy.size() * sizeof(std::int32_t)) == 0) {
			if (!chunk.pressureRest) {
				chunk.pressureRest = true;
				++chunk.pressureVersion;
				block.key.clear();
			}
			continue;
		}
		if (chunk.pressureRest) {
			chunk.pressureRest = false;
			chunk.pressureQuiet = 0;
		}
		bool differs = block.key.size() != static_cast<std::size_t>(cellCount);
		if (differs) block.key.assign(static_cast<std::size_t>(cellCount), 0);
		if (block.vx.size() != haloCells) {
			block.vx.assign(haloCells, 0.0f);
			block.vy.assign(haloCells, 0.0f);
		}
		std::uint16_t *key = block.key.data();
		for (std::int32_t ly = 0; ly < size; ++ly) {
			float *vx = block.vx.data() + halo(0, ly);
			float *vy = block.vy.data() + halo(0, ly);
			for (std::int32_t lx = 0; lx < size; ++lx) {
				const std::int32_t cell = ly * size + lx;
				const std::int32_t index = chunk.cells[cell];
				std::uint16_t	   code = 0;
				vx[lx] = 0.0f;
				vy[lx] = 0.0f;
				if (index >= 0) {
					Particle &q = _particles[static_cast<std::size_t>(index)];
					if (solid[q.material]) {
						code = 1;
					} else if (liquid[q.material]) {
						const bool solved = solvedIn(chunk, q);
						code = static_cast<std::uint16_t>(2 + 2 * q.material + solved);
						if (solved) {
							block.active = true;
							float gx = uniformX;
							float gy = uniformY;
							if (_fieldMode) {
								const LocalGravity g = localGravity(q, false);
								gx = g.x;
								gy = g.y;
							}
							float ax = gx * scale[q.material];
							float ay = gy * scale[q.material];
							if (haveForces) {
								ax += _forces[static_cast<std::size_t>(index)].x;
								ay += _forces[static_cast<std::size_t>(index)].y;
							}
							vx[lx] = q.velocityX + ax * dt;
							vy[lx] = q.velocityY + ay * dt;
						}
					}
				}
				differs |= key[cell] != code;
				key[cell] = code;
			}
		}
		if (differs) ++chunk.pressureVersion;
		block.moved = differs;
		block.dirty = differs || !block.built;
		if (!block.active) {
			chunk.pressureQuiet = 0;
			continue;
		}
		if (chunk.pressure.empty())
			chunk.pressure.assign(static_cast<std::size_t>(cellCount), 0.0f);
	}
	std::vector<Block *> &solving = work.solving;
	solving.clear();
	for (Block *block : blocks)
		if (block->active) solving.push_back(block);
	const long active = static_cast<long>(solving.size());

	// A chunk's faces and levels, rebuilt when its cells, or a neighbour's
	// that it reads, changed.
	const auto build = [&](Block &block) {
		const Chunk &chunk = *block.chunk;
		block.deps.clear();
		const auto depend = [&block](std::int32_t x, std::int32_t y,
									 const Chunk *near) {
			for (const PressureWork::Dep &dep : block.deps)
				if (dep.x == x && dep.y == y) return;
			block.deps.push_back(PressureWork::Dep{
				x, y, near, near != nullptr ? near->pressureVersion : 0u});
		};
		const Chunk *around[9];
		for (int j = 0; j < 3; ++j)
			for (int i = 0; i < 3; ++i) {
				around[j * 3 + i] =
					findChunk(chunk.chunkX + i - 1, chunk.chunkY + j - 1);
				if ((i == 1) != (j == 1))
					depend(chunk.chunkX + i - 1, chunk.chunkY + j - 1,
						   around[j * 3 + i]);
			}
		block.levels.resize(static_cast<std::size_t>(levels));
		Level &f = block.levels[0];
		sizeLevel(f, size, chunk.chunkX, chunk.chunkY);
		for (std::vector<float> &beta : block.beta)
			beta.assign(static_cast<std::size_t>(cellCount), 0.0f);
		block.solved.assign(static_cast<std::size_t>(cellCount), 0);
		block.fixed.clear();
		std::vector<Link> made;
		for (std::int32_t cell = 0; cell < cellCount; ++cell) {
			const std::int32_t index = chunk.cells[cell];
			if (index < 0) continue;
			const Particle &self = _particles[static_cast<std::size_t>(index)];
			if (!solvedIn(chunk, self)) continue;
			const std::size_t  at0 = static_cast<std::size_t>(cell);
			const std::int32_t lx = cell & _mask;
			const std::int32_t ly = cell >> _shift;
			const float		  *beta1 = &pair[self.material * kinds];
			const std::int32_t gx0 = (chunk.chunkX << _shift) + lx;
			const std::int32_t gy0 = (chunk.chunkY << _shift) + ly;
			block.solved[at0] = 1;
			const bool inside =
				lx > 0 && ly > 0 && lx < size - 1 && ly < size - 1 &&
				(!fixed ||
				 (gx0 > 0 && gy0 > 0 && gx0 < width - 1 && gy0 < height - 1));
			for (int k = 0; k < 4; ++k) {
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
						depend(gx >> _shift, gy >> _shift, near);
						open = near != nullptr;
					}
				}
				if (!open) continue;
				float beta = beta1[self.material];
				bool  solvedFace = false;
				if (near != nullptr) {
					const std::size_t at = static_cast<std::size_t>(
						inside ? cell + faceX[k] + (faceY[k] << _shift)
							   : ((gy & _mask) << _shift) | (gx & _mask));
					const std::int32_t other = near->cells[at];
					if (other >= 0) {
						const Particle &q = _particles[static_cast<std::size_t>(other)];
						if (solid[q.material]) continue;
						if (liquid[q.material]) {
							beta = beta1[q.material];
							if (solvedIn(*near, q)) {
								// A same-colour neighbour (odd wrap) would
								// race; that face is closed instead.
								if (!inside && ((gx + gy) & 1) == ((gx0 + gy0) & 1))
									continue;
								solvedFace = true;
								f.coef[k][at0] = beta;
								const bool direct = near == &chunk &&
													gx == gx0 + faceX[k] &&
													gy == gy0 + faceY[k];
								if (!direct) {
									made.push_back(Link{
										halo(lx + faceX[k], ly + faceY[k]),
										halo(gx & _mask, gy & _mask),
										work.blocks.at(near).get(), cell, k,
										static_cast<std::int32_t>(at)});
									f.linked[at0] |= static_cast<std::uint8_t>(1u << k);
								}
							} else if (!near->pressure.empty()) {
								block.fixed.push_back(PressureWork::Fixed{
									cell, k, beta, &near->pressure[at]});
							}
						}
					}
				}
				block.beta[k][at0] = beta;
				if (!solvedFace) f.bound[at0] += beta;
			}
		}
		for (const Link &link : made)
			f.links[((link.cell & _mask) + (link.cell >> _shift) + f.parity) & 1]
				.push_back(link);
		finish(f, block.solved);
		for (int l = 1; l < levels; ++l) {
			block.levels[static_cast<std::size_t>(l)].n = size >> l;
			coarsen(block, l);
		}
		block.p.assign(haloCells, 0.0f);
		block.d.assign(haloCells, 0.0f);
		block.q.assign(static_cast<std::size_t>(cellCount), 0.0f);
		block.rhs.assign(static_cast<std::size_t>(cellCount), 0.0f);
		block.built = true;
	};
	const auto getP = [](Block &b) { return b.p.data(); };
	const auto getD = [](Block &b) { return b.d.data(); };
	const auto getVx = [](Block &b) { return b.vx.data(); };
	const auto getVy = [](Block &b) { return b.vy.data(); };
	const auto both = [](Block &b, auto get) {
		exchange(b, b.levels[0].links[0], get);
		exchange(b, b.levels[0].links[1], get);
	};
	// Faces and levels where needed; this tick's right-hand side: the
	// fixed p beyond, minus the flow out of the cell over dt.
#pragma omp parallel for schedule(dynamic, 1) num_threads(threads) if (active > 1)
	for (long c = 0; c < active; ++c) {
		Block &block = *solving[static_cast<std::size_t>(c)];
		if (!block.dirty)
			for (const PressureWork::Dep &dep : block.deps) {
				const Chunk *near = findChunk(dep.x, dep.y);
				if (near != dep.chunk ||
					(near != nullptr && near->pressureVersion != dep.version)) {
					block.dirty = true;
					break;
				}
			}
		if (block.dirty) build(block);
		both(block, getVx);
		both(block, getVy);
		const float *mask = block.levels[0].mask.data();
		float		 u[4][maxSide];
		for (std::int32_t ly = 0; ly < size; ++ly) {
			const std::int32_t at = ly * size;
			float			  *rhs = block.rhs.data() + at;
			faceRow(block, ly, u);
#pragma omp simd
			for (std::int32_t lx = 0; lx < size; ++lx)
				rhs[lx] = -mask[at + lx] * (u[1][lx] - u[0][lx] + u[3][lx] - u[2][lx]) / dt;
		}
		for (const PressureWork::Fixed &face : block.fixed)
			block.rhs[face.cell] += face.beta * *face.p;
		float		*p = block.p.data();
		const float *kept = block.chunk->pressure.data();
		for (std::int32_t ly = 0; ly < size; ++ly)
			std::copy(kept + ly * size, kept + (ly + 1) * size, p + halo(0, ly));
	}

	// M13: the GPU can solve the flattened system (red-black sweeps from
	// the warm start) instead of the CPU's preconditioned CG; the CPU
	// correction below then works from the pressures it returns. Compare
	// mode runs both and keeps the CPU's.
	bool						 gpuSolved = false;
	std::vector<float>			 gpuP;
	std::vector<std::int32_t>	 flatOf;
	{
		std::size_t solvedCells = 0;
		for (long c = 0; c < active; ++c)
			for (const float m : solving[static_cast<std::size_t>(c)]->levels[0].mask)
				solvedCells += m > 0.0f;
		_compute.pressureCells = solvedCells;
		_compute.pressureGpu = false;
		_compute.pressureCompare = 0.0f;
		_compute.pressureReason = "CPU";
		bool wantGpu = false;
		switch (_computeModes.getFluids()) {
		case Settings::Compute::Cpu:
			_compute.pressureReason = "CPU (chosen)";
			break;
		case Settings::Compute::Gpu:
			wantGpu = true;
			break;
		case Settings::Compute::Auto:
			wantGpu = _fluidEvaluator != nullptr && solvedCells >= _gpuMinFluid;
			if (!wantGpu)
				_compute.pressureReason =
					_fluidEvaluator == nullptr
						? "CPU (auto: no GPU compute)"
						: "CPU (auto: under " + std::to_string(_gpuMinFluid) + " cells)";
			break;
		}
		if (wantGpu && _fluidEvaluator == nullptr)
			_compute.pressureReason = "CPU (GPU unavailable)";
		if ((wantGpu || _computeModes.compareFluids) && _fluidEvaluator != nullptr &&
			solvedCells > 0) {
			std::unordered_map<const Chunk *, long> blockOf;
			for (long c = 0; c < active; ++c)
				blockOf[solving[static_cast<std::size_t>(c)]->chunk] = c;
			flatOf.assign(static_cast<std::size_t>(active * cellCount), -1);
			FluidEvaluator::PressureJob job;
			job.iterations = std::max(1, static_cast<int>(settings.fluids.gpuSweeps));
			for (long c = 0; c < active; ++c) {
				const Level &v = solving[static_cast<std::size_t>(c)]->levels[0];
				for (std::int32_t at = 0; at < cellCount; ++at)
					if (v.mask[static_cast<std::size_t>(at)] > 0.0f)
						flatOf[static_cast<std::size_t>(c * cellCount + at)] =
							static_cast<std::int32_t>(job.diag.size()),
						job.diag.push_back(v.diag[static_cast<std::size_t>(at)]);
			}
			job.rhs.resize(job.diag.size());
			job.p.resize(job.diag.size());
			job.colour.resize(job.diag.size());
			job.neighbour.assign(job.diag.size() * 4, -1);
			job.coef.assign(job.diag.size() * 4, 0.0f);
			// Faces inside a chunk index directly; only border cells look
			// across, through the chunk's 3 x 3 neighbours found once (or
			// the edge rules past a Fixed world's edge).
#pragma omp parallel for schedule(dynamic, 1) num_threads(threads) if (active > 1)
			for (long c = 0; c < active; ++c) {
				Block			  &b = *solving[static_cast<std::size_t>(c)];
				const Level		  &v = b.levels[0];
				const std::int32_t gx0 = b.chunk->chunkX << _shift;
				const std::int32_t gy0 = b.chunk->chunkY << _shift;
				long			   around[9];
				for (int j = 0; j < 3; ++j)
					for (int k = 0; k < 3; ++k) {
						const auto found = blockOf.find(
							findChunk(b.chunk->chunkX + k - 1, b.chunk->chunkY + j - 1));
						around[j * 3 + k] = found == blockOf.end() ? -1 : found->second;
					}
				const std::int32_t *own = flatOf.data() + c * cellCount;
				for (std::int32_t at = 0; at < cellCount; ++at) {
					const std::int32_t i = own[at];
					if (i < 0) continue;
					const std::int32_t lx = at & _mask, ly = at >> _shift;
					const std::size_t  u = static_cast<std::size_t>(i);
					job.rhs[u] = b.rhs[static_cast<std::size_t>(at)];
					job.p[u] = b.p[static_cast<std::size_t>(halo(lx, ly))];
					job.colour[u] = (gx0 + lx + gy0 + ly) & 1;
					for (int k = 0; k < 4; ++k) {
						const float coef = v.coef[k][static_cast<std::size_t>(at)];
						if (coef == 0.0f) continue;
						const std::int32_t nx = lx + faceX[k], ny = ly + faceY[k];
						std::int32_t	   j = -1;
						const std::int32_t gx = gx0 + nx, gy = gy0 + ny;
						if (nx >= 0 && ny >= 0 && nx < size && ny < size &&
							(!fixed || (gx >= 0 && gy >= 0 && gx < width && gy < height))) {
							j = own[(ny << _shift) | nx];
						} else if (!fixed ||
								   (gx >= 0 && gy >= 0 && gx < width && gy < height)) {
							const long n = around[((gy >> _shift) - b.chunk->chunkY + 1) * 3 +
												  (gx >> _shift) - b.chunk->chunkX + 1];
							if (n >= 0)
								j = flatOf[static_cast<std::size_t>(n * cellCount + local(gx, gy))];
						} else {
							const Target target = edges(gx, gy);
							if (target.cell != Cell::Free) continue;
							const auto found =
								blockOf.find(findChunk(target.x >> _shift, target.y >> _shift));
							if (found != blockOf.end())
								j = flatOf[static_cast<std::size_t>(found->second * cellCount +
																	local(target.x, target.y))];
						}
						if (j < 0) continue;
						job.neighbour[u * 4 + static_cast<std::size_t>(k)] = j;
						job.coef[u * 4 + static_cast<std::size_t>(k)] = coef;
					}
				}
			}
			std::string reason;
			if (_fluidEvaluator->pressure(job, gpuP, reason)) {
				if (wantGpu && !_computeModes.compareFluids) {
					for (long c = 0; c < active; ++c) {
						Block &b = *solving[static_cast<std::size_t>(c)];
						for (std::int32_t at = 0; at < cellCount; ++at) {
							const std::int32_t i = flatOf[static_cast<std::size_t>(c * cellCount + at)];
							if (i >= 0)
								b.p[static_cast<std::size_t>(halo(at & _mask, at >> _shift))] =
									gpuP[static_cast<std::size_t>(i)];
						}
					}
					gpuSolved = true;
				}
				if (wantGpu) {
					_compute.pressureGpu = true;
					_compute.pressureReason = _computeModes.compareFluids
												  ? "GPU (compare: CPU result kept)"
												  : "GPU";
				}
			} else if (wantGpu) {
				_compute.pressureReason = "CPU (GPU failed: " + reason + ")";
				gpuP.clear();
			}
		}
	}

	const int cycleCap = std::max(1, static_cast<int>(settings.fluids.pressureCycles));
	// Conjugate gradients on A p = rhs, preconditioned by one V-cycle per
	// iteration. The residual is the volume a cell would gain or lose this
	// tick, in cells.
	const float volume = dt * dt;
	int			cycles = 0;
	int			vcycles = 0;
	bool		done = active == 0;
	double		rz = 0.0;
	double		alpha = 0.0;
	double		beta = 0.0;
	float		tolerance = 0.0f;
	const auto	block = [&](long c) -> Block & {
		 return *solving[static_cast<std::size_t>(c)];
	};
	const auto total = [&]() {
		double sum = 0.0;
		for (long c = 0; c < active; ++c) sum += block(c).dot;
		return sum;
	};
	const auto largest = [&]() {
		float worst = 0.0f;
		for (long c = 0; c < active; ++c) worst = std::max(worst, block(c).worst);
		return worst;
	};
	// z . r over the solved cells, summed per row in a fixed order.
	const auto dotZR = [&](Block &b) {
		const Level &v = b.levels[0];
		double		 sum = 0.0;
		for (std::int32_t ly = 0; ly < size; ++ly) {
			const float *z = v.x.data() + halo(0, ly);
			const float *r = v.b.data() + ly * size;
			const float *mask = v.mask.data() + ly * size;
			float		 part = 0.0f;
#pragma omp simd reduction(+ : part)
			for (std::int32_t lx = 0; lx < size; ++lx) part += mask[lx] * z[lx] * r[lx];
			sum += part;
		}
		return sum;
	};
	// Every thread calls this inside the parallel region: z = M r, with the
	// residual r in level 0's b and z in its x.
	// The levels down to the 4 x 4 gravity blocks (16 per chunk side) run
	// on all threads; the small ones below run on one, which saves a barrier
	// per sweep. The order of the chunks doesn't change the result.
	// A barrier costs more than a few chunks' sweep: small solves use fewer
	// threads.
	const int solveThreads = std::clamp(static_cast<int>(active / 6), 1, threads);
	int		  split = 1;
	while (split < levels - 1 && (size >> split) >= 16) ++split;
	const auto vcycle = [&]() {
#pragma omp for schedule(dynamic, 1)
		for (long c = 0; c < active; ++c) {
			std::vector<float> &x = block(c).levels[0].x;
			std::fill(x.begin(), x.end(), 0.0f);
		}
		for (int l = 0; l < split; ++l) {
			for (int colour = 0; colour < 2; ++colour) {
#pragma omp for schedule(dynamic, 1)
				for (long c = 0; c < active; ++c) sweep(block(c), l, colour);
			}
#pragma omp for schedule(dynamic, 1)
			for (long c = 0; c < active; ++c) restrictDown(block(c), l);
		}
#pragma omp single
		{
			for (int l = split; l + 1 < levels; ++l) {
				for (int colour = 0; colour < 2; ++colour)
					for (long c = 0; c < active; ++c) sweep(block(c), l, colour);
				for (long c = 0; c < active; ++c) restrictDown(block(c), l);
			}
			for (int s = 0; s <= 2 * coarseSweeps; ++s)
				for (long c = 0; c < active; ++c) sweep(block(c), levels - 1, s & 1);
			for (long c = 0; c < active; ++c) prolongUp(block(c), levels - 2);
			for (int l = levels - 2; l >= split; --l) {
				for (int colour = 1; colour >= 0; --colour)
					for (long c = 0; c < active; ++c) sweep(block(c), l, colour);
				for (long c = 0; c < active; ++c) prolongUp(block(c), l - 1);
			}
		}
		for (int l = split - 1; l >= 0; --l)
			for (int colour = 1; colour >= 0; --colour) {
#pragma omp for schedule(dynamic, 1)
				for (long c = 0; c < active; ++c) {
					sweep(block(c), l, colour);
					if (colour == 0 && l > 0) prolongUp(block(c), l - 1);
				}
			}
#pragma omp masked
		++vcycles;
	};
#pragma omp parallel num_threads(solveThreads) if (solveThreads > 1)
	{
#pragma omp for schedule(dynamic, 1)
		for (long c = 0; c < active; ++c) {
			Block &b = block(c);
			both(b, getP);
			b.worst = residual(b.levels[0], b.p.data(), b.rhs.data(),
							   b.levels[0].b.data());
			b.start = b.worst;
			const Level &v = b.levels[0];
			float		 scale = 0.0f;
			for (std::int32_t ly = 0; ly < size; ++ly) {
				const float *p = b.p.data() + halo(0, ly);
				const float *diag = v.diag.data() + ly * size;
				const float *mask = v.mask.data() + ly * size;
#pragma omp simd reduction(max : scale)
				for (std::int32_t lx = 0; lx < size; ++lx)
					scale = std::max(scale, mask[lx] * diag[lx] * std::fabs(p[lx]));
			}
			b.scale = scale;
		}
#pragma omp single
		{
			// Below the tolerance, or below what float p can resolve.
			float scale = 0.0f;
			for (long c = 0; c < active; ++c) scale = std::max(scale, block(c).scale);
			tolerance = std::max(_pressureTolerance / volume,
								 2.0f * std::numeric_limits<float>::epsilon() * scale);
			done = done || gpuSolved || largest() < tolerance;
		}
		if (!done) {
			vcycle();
#pragma omp for schedule(dynamic, 1)
			for (long c = 0; c < active; ++c) {
				Block &b = block(c);
				b.dot = dotZR(b);
				b.d = b.levels[0].x;
			}
#pragma omp single
			rz = total();
		}
		while (!done) {
#pragma omp for schedule(dynamic, 1)
			for (long c = 0; c < active; ++c) {
				Block &b = block(c);
				both(b, getD);
				const Level &v = b.levels[0];
				double		 sum = 0.0;
				for (std::int32_t ly = 0; ly < size; ++ly) {
					const float		  *row = b.d.data() + halo(0, ly);
					const std::int32_t at = ly * size;
					const float		  *c0 = v.coef[0].data() + at;
					const float		  *c1 = v.coef[1].data() + at;
					const float		  *c2 = v.coef[2].data() + at;
					const float		  *c3 = v.coef[3].data() + at;
					const float		  *diag = v.diag.data() + at;
					const float		  *mask = v.mask.data() + at;
					float			  *q = b.q.data() + at;
					float			   part = 0.0f;
#pragma omp simd reduction(+ : part)
					for (std::int32_t lx = 0; lx < size; ++lx) {
						const float value =
							mask[lx] * (diag[lx] * row[lx] - c0[lx] * row[lx - 1] -
										c1[lx] * row[lx + 1] - c2[lx] * row[lx - span] -
										c3[lx] * row[lx + span]);
						q[lx] = value;
						part += value * row[lx];
					}
					sum += part;
				}
				b.dot = sum;
			}
#pragma omp single
			{
				const double dq = total();
				alpha = dq > 0.0 ? rz / dq : 0.0;
				if (!(alpha > 0.0) || !std::isfinite(alpha)) done = true;
			}
			if (done) break;
#pragma omp for schedule(dynamic, 1)
			for (long c = 0; c < active; ++c) {
				Block	   &b = block(c);
				const float a = static_cast<float>(alpha);
				float		worst = 0.0f;
				for (std::int32_t ly = 0; ly < size; ++ly) {
					float		*p = b.p.data() + halo(0, ly);
					const float *d = b.d.data() + halo(0, ly);
					const float *mask = b.levels[0].mask.data() + ly * size;
					const float *q = b.q.data() + ly * size;
					float		*r = b.levels[0].b.data() + ly * size;
#pragma omp simd reduction(max : worst)
					for (std::int32_t lx = 0; lx < size; ++lx) {
						p[lx] += a * mask[lx] * d[lx];
						r[lx] -= a * q[lx];
						worst = std::max(worst, std::fabs(r[lx]));
					}
				}
				b.worst = worst;
			}
#pragma omp single
			{
				++cycles;
				done = largest() < tolerance ||
					   cycles >= cycleCap;
			}
			if (done) break;
			vcycle();
#pragma omp for schedule(dynamic, 1)
			for (long c = 0; c < active; ++c) block(c).dot = dotZR(block(c));
#pragma omp single
			{
				const double next = total();
				beta = rz != 0.0 ? next / rz : 0.0;
				rz = next;
			}
#pragma omp for schedule(dynamic, 1)
			for (long c = 0; c < active; ++c) {
				Block	   &b = block(c);
				const float s = static_cast<float>(beta);
				for (std::int32_t ly = 0; ly < size; ++ly) {
					float		*d = b.d.data() + halo(0, ly);
					const float *z = b.levels[0].x.data() + halo(0, ly);
					const float *mask = b.levels[0].mask.data() + ly * size;
#pragma omp simd
					for (std::int32_t lx = 0; lx < size; ++lx)
						d[lx] = mask[lx] * (z[lx] + s * d[lx]);
				}
			}
		}

		// Correct the face velocities by the pressure step; a cell takes the
		// mean of its two faces on each axis, capped at the speed limit.
#pragma omp for schedule(dynamic, 1)
		for (long c = 0; c < active; ++c) both(block(c), getP);
#pragma omp for schedule(dynamic, 1)
		for (long c = 0; c < active; ++c) {
			Block		&b = block(c);
			Chunk		&chunk = *b.chunk;
			const Level &v = b.levels[0];
			float		*ux = b.q.data();
			float		*uy = b.levels[0].r.data();
			float u[4][maxSide];
			for (std::int32_t ly = 0; ly < size; ++ly) {
				const std::int32_t at = ly * size;
				const float		  *p = b.p.data() + halo(0, ly);
				const float *c0 = v.coef[0].data() + at, *c1 = v.coef[1].data() + at;
				const float *c2 = v.coef[2].data() + at, *c3 = v.coef[3].data() + at;
				const float *b0 = b.beta[0].data() + at, *b1 = b.beta[1].data() + at;
				const float *b2 = b.beta[2].data() + at, *b3 = b.beta[3].data() + at;
				faceRow(b, ly, u);
#pragma omp simd
				for (std::int32_t lx = 0; lx < size; ++lx) {
					// p beyond a face: the neighbour's when solved, else 0
					// (fixed p is added below).
					const float here = p[lx];
					const float left = c0[lx] != 0.0f ? p[lx - 1] : 0.0f;
					const float right = c1[lx] != 0.0f ? p[lx + 1] : 0.0f;
					const float up = c2[lx] != 0.0f ? p[lx - span] : 0.0f;
					const float down = c3[lx] != 0.0f ? p[lx + span] : 0.0f;
					const float u0 = u[0][lx] - dt * b0[lx] * (here - left);
					const float u1 = u[1][lx] - dt * b1[lx] * (right - here);
					const float u2 = u[2][lx] - dt * b2[lx] * (here - up);
					const float u3 = u[3][lx] - dt * b3[lx] * (down - here);
					ux[at + lx] = 0.5f * (u0 + u1);
					uy[at + lx] = 0.5f * (u2 + u3);
				}
			}
			for (const PressureWork::Fixed &face : b.fixed) {
				const float push = 0.5f * dt * face.beta * *face.p;
				(face.face < 2 ? ux : uy)[face.cell] += (face.face & 1) ? -push : push;
			}
			// Sleeping liquid isn't a wall: when the solved cell beside it
			// moves along that face (toward it or away), it wakes, so a
			// draining arm or a slow flow through a neck isn't pinned by
			// pressure kept from before.
			b.wake.clear();
			for (const PressureWork::Fixed &face : b.fixed) {
				const float along = (face.face < 2 ? ux : uy)[face.cell];
				if (along * along < _solvedWakeSpeed * _solvedWakeSpeed) continue;
				b.wake.push_back((chunk.chunkX << _shift) + (face.cell & _mask) +
								 faceX[face.face]);
				b.wake.push_back((chunk.chunkY << _shift) + (face.cell >> _shift) +
								 faceY[face.face]);
			}
			for (std::int32_t cell = 0; cell < cellCount; ++cell) {
				if (!b.solved[static_cast<std::size_t>(cell)]) continue;
				float		vx = ux[cell];
				float		vy = uy[cell];
				const float speed2 = vx * vx + vy * vy;
				if (speed2 > limit * limit) {
					const float cut = limit / std::sqrt(speed2);
					vx *= cut;
					vy *= cut;
				}
				const std::size_t index = static_cast<std::size_t>(chunk.cells[cell]);
				Particle		 &q = _particles[index];
				q.velocityX = vx;
				q.velocityY = vy;
				_pressured[index] = 1;
				chunk.pressure[static_cast<std::size_t>(cell)] =
					b.p[static_cast<std::size_t>(halo(cell & _mask, cell >> _shift))];
			}
			const bool quiet = !b.moved && b.start < tolerance;
			chunk.pressureQuiet =
				quiet ? static_cast<std::uint16_t>(
							std::min(chunk.pressureQuiet + 1, quietTicks))
					  : 0;
			b.copy.assign(chunk.cells.begin(), chunk.cells.end());
			b.layout = layout;
		}
	}
	_pressureIterations = vcycles;
	// Compare mode: the largest CPU/GPU pressure difference, relative to the
	// largest CPU pressure.
	if (_computeModes.compareFluids && !gpuP.empty()) {
		float worst = 0.0f, largestP = 0.0f;
		for (long c = 0; c < active; ++c) {
			const Block &b = *solving[static_cast<std::size_t>(c)];
			for (std::int32_t at = 0; at < cellCount; ++at) {
				const std::int32_t i = flatOf[static_cast<std::size_t>(c * cellCount + at)];
				if (i < 0) continue;
				const float cpu = b.chunk->pressure[static_cast<std::size_t>(at)];
				largestP = std::max(largestP, std::fabs(cpu));
				worst = std::max(worst, std::fabs(cpu - gpuP[static_cast<std::size_t>(i)]));
			}
		}
		_compute.pressureCompare = largestP > 0.0f ? worst / largestP : 0.0f;
	}
	for (Block *block : solving)
		for (std::size_t i = 0; i + 1 < block->wake.size(); i += 2) {
			const Target target = edges(block->wake[i], block->wake[i + 1]);
			if (target.cell != Cell::Free) continue;
			Chunk *near = findChunk(target.x >> _shift, target.y >> _shift);
			if (near == nullptr) continue;
			const std::int32_t index = near->cells[local(target.x, target.y)];
			if (index < 0) continue;
			_particles[static_cast<std::size_t>(index)].still = 0;
			near->awake = std::max(near->awake, _wakeTicks);
			near->pressureRest = false;
		}
	return *this;
}
