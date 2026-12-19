// N-body gravity (M4). Part of World, kept in its own file.
//
// Every tick: the mass of each 4x4 block is summed (only in awake chunks;
// sleeping chunks keep their cached blocks, which is the "static solids"
// cache), a Barnes–Hut tree is built over the blocks, and the field
// (acceleration and potential φ) is evaluated at the centre of every block
// of the awake chunks, in parallel. Sleeping chunks are refreshed on a
// round-robin every _fieldRefreshTicks. A particle reads its field by
// bilinear interpolation between the four nearest block centres.
#include "World.hpp"
#include "Profiler.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>

namespace {

bool isGasKind(const Substance &substance) {
	return substance.getKind() == Substance::Kind::Gas;
}

// The nearest of 8 directions (0 = +x, 2 = +y), without atan2: the
// borders between sectors sit at tan(22.5°) of the larger component.
int sectorOf(float x, float y) {
	constexpr float border = 0.41421356f;
	const float		ax = std::abs(x);
	const float		ay = std::abs(y);
	if (ay <= border * ax) return x >= 0.0f ? 0 : 4;
	if (ax <= border * ay) return y > 0.0f ? 2 : 6;
	if (x > 0.0f) return y > 0.0f ? 1 : 7;
	return y > 0.0f ? 3 : 5;
}

// Unit vectors of the 8 directions.
constexpr float diagonal = 0.70710678f;
constexpr float sectorX[8] = {1.0f, diagonal, 0.0f, -diagonal,
							  -1.0f, -diagonal, 0.0f, diagonal};
constexpr float sectorY[8] = {0.0f, diagonal, 1.0f, diagonal,
							  0.0f, -diagonal, -1.0f, -diagonal};

} // namespace

// `mass` and `gas` are per material (gas mass already scaled).
World &World::aggregateMass(Chunk &chunk, const std::vector<float> &mass,
							const std::vector<std::uint8_t> &gas) {
	PROFILE_ZONE("aggregateMass");
	const std::size_t blocks = static_cast<std::size_t>(_blocks) * _blocks;
	chunk.blockMass.assign(blocks, 0.0f);
	chunk.blockX.assign(blocks, 0.0f);
	chunk.blockY.assign(blocks, 0.0f);
	chunk.blockSolid.assign(blocks, 0);
	for (int ly = 0; ly < _size; ++ly)
		for (int lx = 0; lx < _size; ++lx) {
			const std::int32_t index =
				chunk.cells[(static_cast<std::size_t>(ly) << _shift) |
							static_cast<std::size_t>(lx)];
			if (index < 0) continue;
			const Particle &particle = _particles[static_cast<std::size_t>(index)];
			const float		m = mass[particle.material];
			const std::size_t block =
				static_cast<std::size_t>(ly / _blockSize) * _blocks +
				static_cast<std::size_t>(lx / _blockSize);
			chunk.blockMass[block] += m;
			chunk.blockX[block] += m * (lx + particle.offsetX);
			chunk.blockY[block] += m * (ly + particle.offsetY);
			if (!gas[particle.material]) ++chunk.blockSolid[block];
		}
	for (std::size_t block = 0; block < blocks; ++block) {
		if (chunk.blockMass[block] <= 0.0f) continue;
		chunk.blockX[block] /= chunk.blockMass[block];
		chunk.blockY[block] /= chunk.blockMass[block];
	}
	chunk.hasMass = true;
	return *this;
}

World &World::evaluateFields() {
	PROFILE_ZONE("evaluateFields");
	const std::size_t blocks = static_cast<std::size_t>(_blocks) * _blocks;
	std::vector<Chunk *> due;
	for (Chunk *chunk : sortedChunks()) {
		if (chunk->count == 0) continue;
		const std::uint64_t stagger =
			static_cast<std::uint64_t>(static_cast<std::uint32_t>(
				chunk->chunkX * 73856093 ^ chunk->chunkY * 19349663));
		// Awake chunks every few ticks, a third of them each tick; quiet
		// ones every _fieldRefreshTicks. The field changes slowly next to
		// the cost of a tree walk per block.
		const std::uint64_t every =
			chunk->awake > 0 ? _awakeFieldTicks : _fieldRefreshTicks;
		if (!chunk->hasField || (_tick + stagger) % every == 0)
			due.push_back(chunk);
	}
	// Empty chunks next to awake ones get a field too: particles can cross
	// into them during the scan.
	for (Chunk *chunk : sortedChunks()) {
		if (chunk->count != 0 || chunk->hasField) continue;
		bool nearAwake = false;
		for (int dy = -1; dy <= 1 && !nearAwake; ++dy)
			for (int dx = -1; dx <= 1 && !nearAwake; ++dx) {
				const Chunk *near = findChunk(chunk->chunkX + dx, chunk->chunkY + dy);
				nearAwake = near != nullptr && near->awake > 0 && near->count > 0;
			}
		if (nearAwake) due.push_back(chunk);
	}
	for (Chunk *chunk : due) {
		chunk->fieldX.resize(blocks);
		chunk->fieldY.resize(blocks);
		chunk->fieldPhi.resize(blocks);
	}
	const std::size_t count = due.size() * blocks;
	const auto centre = [this, &due, blocks](std::size_t job) {
		const Chunk		 *chunk = due[job / blocks];
		const std::size_t block = job % blocks;
		const double	  size = _blockSize;
		return std::pair<double, double>(
			static_cast<double>(chunk->chunkX) * _size +
				(static_cast<double>(block % static_cast<std::size_t>(_blocks)) +
				 0.5) * size,
			static_cast<double>(chunk->chunkY) * _size +
				(static_cast<double>(block / static_cast<std::size_t>(_blocks)) +
				 0.5) * size);
	};
	const auto start = std::chrono::steady_clock::now();
	std::vector<GravityField::Sample> cpu;
	std::vector<GravityField::Sample> gpu;
	const auto runCpu = [&] {
		cpu.resize(count);
		const long jobs = static_cast<long>(count);
#pragma omp parallel for schedule(dynamic, 64)
		for (long job = 0; job < jobs; ++job) {
			const auto [x, y] = centre(static_cast<std::size_t>(job));
			cpu[static_cast<std::size_t>(job)] = _gravity.at(x, y);
		}
	};
	// The GPU pays a fixed cost per dispatch and readback, so Auto only
	// uses it for enough samples.
	_compute.usedGpu = false;
	bool wantGpu = false;
	switch (_computeModes.getGravityField()) {
	case Settings::Compute::Cpu:
		_compute.reason = "CPU (chosen)";
		break;
	case Settings::Compute::Gpu:
		wantGpu = true;
		break;
	case Settings::Compute::Auto:
		wantGpu = _evaluator != nullptr && count >= _gpuMinSamples;
		if (!wantGpu)
			_compute.reason =
				_evaluator == nullptr
					? "CPU (auto: no GPU compute)"
					: "CPU (auto: under " + std::to_string(_gpuMinSamples) +
						  " samples)";
		break;
	}
	if (wantGpu && _evaluator == nullptr)
		_compute.reason = "CPU (GPU unavailable)";
	if ((wantGpu || _computeModes.compareGravity) && _evaluator != nullptr && count > 0) {
		const double originX = _gpuTree ? _treeOriginX : _gravity.getOriginX();
		const double originY = _gpuTree ? _treeOriginY : _gravity.getOriginY();
		std::vector<FieldEvaluator::Point> points(count);
		for (std::size_t job = 0; job < count; ++job) {
			const auto [x, y] = centre(job);
			points[job] = {static_cast<float>(x - originX),
						   static_cast<float>(y - originY)};
		}
		std::string reason;
		const bool	done =
			_gpuTree ? _evaluator->evaluateMasses(_masses, _attractors, _params,
												  originX, originY, points, gpu,
												  reason)
					 : _evaluator->evaluate(_gravity, points, gpu, reason);
		if (done) {
			if (wantGpu) {
				_compute.usedGpu = true;
				_compute.reason = _gpuTree ? "GPU (tree built on the GPU)" : "GPU";
			}
		} else {
			gpu.clear();
			if (wantGpu) _compute.reason = "CPU (GPU failed: " + reason + ")";
		}
	}
	if ((!_compute.usedGpu || _computeModes.compareGravity) && !_cpuTreeBuilt) {
		_gravity.build(_masses, _attractors, _params);
		_cpuTreeBuilt = true;
	}
	_compute.gpuTree = _compute.usedGpu && _gpuTree;
	if (_compute.gpuTree)
		_compute.treeReason = "GPU (LBVH)";
	else if (_gpuTree)
		_compute.treeReason = "CPU (the field ran on the CPU)";
	if (!_compute.usedGpu || _computeModes.compareGravity) runCpu();
	// Compare mode: the largest difference between the two, relative to the
	// RMS pull, so it reads the same at any G.
	_compute.compareError = 0.0f;
	if (_computeModes.compareGravity && !gpu.empty() && gpu.size() == cpu.size()) {
		double rms = 0.0;
		double worst = 0.0;
		for (const GravityField::Sample &sample : cpu)
			rms += sample.x * sample.x + sample.y * sample.y;
		rms = std::sqrt(rms / static_cast<double>(cpu.size()));
		for (std::size_t i = 0; i < cpu.size(); ++i)
			worst = std::max(worst, static_cast<double>(std::hypot(
										gpu[i].x - cpu[i].x, gpu[i].y - cpu[i].y)));
		_compute.compareError =
			rms > 0.0 ? static_cast<float>(worst / rms) : 0.0f;
	}
	const std::vector<GravityField::Sample> &chosen =
		_compute.usedGpu ? gpu : cpu;
	for (std::size_t job = 0; job < count; ++job) {
		Chunk			 *chunk = due[job / blocks];
		const std::size_t block = job % blocks;
		chunk->fieldX[block] = chosen[job].x;
		chunk->fieldY[block] = chosen[job].y;
		chunk->fieldPhi[block] = chosen[job].potential;
	}
	_compute.samples = count;
	_compute.ms = std::chrono::duration<float, std::milli>(
					  std::chrono::steady_clock::now() - start)
					  .count();
	for (Chunk *chunk : due) {
		chunk->hasField = true;
		chunk->fieldTick = _tick;
	}
	_fieldEvaluations = count;
	return *this;
}

// The potential of the surface: a high percentile over the blocks holding
// solids or liquids, so heights are measured from the outermost ground and a
// few grains in the air don't lift the atmosphere. φ is only relative, so
// this is the zero of "height". The pull at the surface (mean over the
// outermost few percent) turns potential differences into cells.
World &World::findSurfacePotential() {
	PROFILE_ZONE("findSurfacePotential");
	struct Ground {
		float phi;
		float weight;
		float pull;
		bool  operator<(const Ground &other) const {
			return phi != other.phi ? phi < other.phi : pull < other.pull;
		}
	};
	std::vector<Ground> ground;
	float		deepest = 0.0f;
	float		deepestPull = 0.0f;
	bool		any = false;
	const float size = static_cast<float>(_blockSize);
	for (Chunk *chunk : sortedChunks()) {
		if (!chunk->hasField || !chunk->hasMass) continue;
		for (std::size_t block = 0; block < chunk->fieldPhi.size(); ++block) {
			const float x = static_cast<float>(chunk->chunkX * _size) +
							(static_cast<float>(block % _blocks) + 0.5f) * size;
			const float y = static_cast<float>(chunk->chunkY * _size) +
							(static_cast<float>(block / _blocks) + 0.5f) * size;
			const float phi =
				chunk->fieldPhi[block] - (x * _uniformX + y * _uniformY);
			const float gx = chunk->fieldX[block] + _uniformX;
			const float gy = chunk->fieldY[block] + _uniformY;
			const float pull = std::sqrt(gx * gx + gy * gy);
			if (!any || phi < deepest) {
				deepest = phi;
				deepestPull = pull;
			}
			any = true;
			if (block < chunk->blockSolid.size() && chunk->blockSolid[block] > 0)
				ground.push_back(Ground{
					phi, static_cast<float>(chunk->blockSolid[block]), pull});
		}
	}
	if (ground.empty()) {
		_phiSurface = deepest;
		_gSurface = deepestPull;
		return *this;
	}
	std::sort(ground.begin(), ground.end());
	float total = 0.0f;
	for (const Ground &g : ground) total += g.weight;
	constexpr float outermost = 0.05f;
	const float		from = total * (_groundPercentile - outermost);
	const float		wanted = total * _groundPercentile;
	float			seen = 0.0f;
	float			pullSum = 0.0f;
	float			pullWeight = 0.0f;
	_phiSurface = ground.back().phi;
	for (const Ground &g : ground) {
		seen += g.weight;
		if (seen >= from) {
			pullSum += g.pull * g.weight;
			pullWeight += g.weight;
		}
		if (seen >= wanted) {
			_phiSurface = g.phi;
			break;
		}
	}
	_gSurface = pullWeight > 0.0f ? pullSum / pullWeight : ground.back().pull;
	return *this;
}

World &World::prepareGravity(const Settings &settings) {
	PROFILE_ZONE("prepareGravity");
	const auto				 start = std::chrono::steady_clock::now();
	const Settings::Gravity &gravity = settings.gravity;
	_masses.clear();
	if (gravity.nbody) {
		const std::vector<Chunk *> chunks = sortedChunks();
		std::vector<float>		   mass(_materials.size());
		std::vector<std::uint8_t>  gas(_materials.size());
		for (std::size_t m = 0; m < mass.size(); ++m) {
			gas[m] = isGasKind(_materials.at(m));
			mass[m] = _materials.at(m).getProperties().density *
					  (gas[m] ? gravity.gasMass : 1.0f);
		}
		std::vector<Chunk *> due;
		for (Chunk *chunk : chunks)
			if (chunk->awake > 0 || !chunk->hasMass) due.push_back(chunk);
		// Each chunk sums its own cells in order: the result doesn't depend
		// on the thread count.
		const long count = static_cast<long>(due.size());
#pragma omp parallel for schedule(dynamic, 1) if (count > 1)
		for (long i = 0; i < count; ++i)
			aggregateMass(*due[static_cast<std::size_t>(i)], mass, gas);
		const float size = static_cast<float>(_size);
		for (Chunk *chunk : chunks)
			for (std::size_t block = 0; block < chunk->blockMass.size(); ++block)
				if (chunk->blockMass[block] > 0.0f)
					_masses.push_back(GravityField::Mass{
						static_cast<double>(chunk->chunkX) * size +
							chunk->blockX[block],
						static_cast<double>(chunk->chunkY) * size +
							chunk->blockY[block],
						chunk->blockMass[block]});
	}
	_params = GravityField::Params{gravity.strength, gravity.theta,
								   gravity.softening};
	// With the GPU path and enough masses the GPU builds the tree itself;
	// the CPU tree is only built when something needs it (compare mode,
	// the tree overlays, or a GPU failure).
	// The GPU tree is only walked by the GPU field, so a CPU field needs
	// the CPU tree whatever the tree setting says.
	const Settings::Compute treeMode = _computeModes.getGravityTree();
	const Settings::Compute fieldMode = _computeModes.getGravityField();
	_gpuTree = false;
	if (!gravity.nbody || _masses.empty())
		_compute.treeReason = "CPU (no masses)";
	else if (treeMode == Settings::Compute::Cpu)
		_compute.treeReason = "CPU (chosen)";
	else if (_evaluator == nullptr)
		_compute.treeReason = treeMode == Settings::Compute::Auto
								  ? "CPU (auto: no GPU compute)"
								  : "CPU (GPU unavailable)";
	else if (fieldMode == Settings::Compute::Cpu)
		_compute.treeReason = "CPU (the field runs on the CPU)";
	else if (treeMode == Settings::Compute::Auto &&
			 _masses.size() < _gpuMinMasses)
		_compute.treeReason =
			"CPU (auto: under " + std::to_string(_gpuMinMasses) + " masses)";
	else
		_gpuTree = true;
	const bool needCpuTree = !_gpuTree || _computeModes.compareGravity ||
							 settings.render.showTree ||
							 settings.render.showMassCentres;
	if (_gpuTree) {
		double minX = _masses.front().x, maxX = minX;
		double minY = _masses.front().y, maxY = minY;
		for (const GravityField::Mass &mass : _masses) {
			minX = std::min(minX, mass.x);
			maxX = std::max(maxX, mass.x);
			minY = std::min(minY, mass.y);
			maxY = std::max(maxY, mass.y);
		}
		_treeOriginX = std::floor((minX + maxX) * 0.5 / _blockSize) * _blockSize;
		_treeOriginY = std::floor((minY + maxY) * 0.5 / _blockSize) * _blockSize;
	}
	_gravity.build(needCpuTree ? _masses : std::vector<GravityField::Mass>{},
				   _attractors, _params);
	_cpuTreeBuilt = needCpuTree;
	evaluateFields();
	// The ground level moves slowly next to the cost of sorting every
	// ground block, so it is found again every few ticks.
	if (!_surfaceKnown || _tick - _surfaceTick >= _surfaceTicks) {
		findSurfacePotential();
		_surfaceTick = _tick;
		_surfaceKnown = true;
	}
	_gravityMs = std::chrono::duration<float, std::milli>(
					 std::chrono::steady_clock::now() - start)
					 .count();
	return *this;
}

bool World::blockField(std::int64_t blockX, std::int64_t blockY,
					   GravityField::Sample &sample) const {
	const std::int64_t cellX = blockX * _blockSize;
	const std::int64_t cellY = blockY * _blockSize;
	const Chunk		  *chunk = findChunk(static_cast<std::int32_t>(cellX >> _shift),
										 static_cast<std::int32_t>(cellY >> _shift));
	if (chunk == nullptr || !chunk->hasField) return false;
	const std::size_t block =
		static_cast<std::size_t>((cellY & _mask) / _blockSize) * _blocks +
		static_cast<std::size_t>((cellX & _mask) / _blockSize);
	sample.x = chunk->fieldX[block];
	sample.y = chunk->fieldY[block];
	sample.potential = chunk->fieldPhi[block];
	return true;
}

// Bilinear between the four nearest block centres; blocks without a field
// drop out and the rest are reweighted. Where no block has one (a particle
// that just entered an empty chunk) the tree is walked directly.
GravityField::Sample World::sampleField(float x, float y) const {
	const float		   fx = x / _blockSize - 0.5f;
	const float		   fy = y / _blockSize - 0.5f;
	const std::int64_t bx = static_cast<std::int64_t>(std::floor(fx));
	const std::int64_t by = static_cast<std::int64_t>(std::floor(fy));
	const float		   tx = fx - static_cast<float>(bx);
	const float		   ty = fy - static_cast<float>(by);
	GravityField::Sample result;
	// Usually all four blocks are in one chunk: one lookup, four reads.
	const std::int64_t chunkX = (bx * _blockSize) >> _shift;
	const std::int64_t chunkY = (by * _blockSize) >> _shift;
	const std::int64_t lbx = bx - chunkX * _blocks;
	const std::int64_t lby = by - chunkY * _blocks;
	if (lbx < _blocks - 1 && lby < _blocks - 1) {
		const Chunk *chunk = findChunk(static_cast<std::int32_t>(chunkX),
									   static_cast<std::int32_t>(chunkY));
		if (chunk != nullptr && chunk->hasField) {
			const std::size_t i = static_cast<std::size_t>(lby * _blocks + lbx);
			const std::size_t row = static_cast<std::size_t>(_blocks);
			const float		  w00 = (1.0f - tx) * (1.0f - ty);
			const float		  w10 = tx * (1.0f - ty);
			const float		  w01 = (1.0f - tx) * ty;
			const float		  w11 = tx * ty;
			const auto blend = [&](const std::vector<float> &f) {
				return w00 * f[i] + w10 * f[i + 1] + w01 * f[i + row] +
					   w11 * f[i + row + 1];
			};
			result.x = blend(chunk->fieldX);
			result.y = blend(chunk->fieldY);
			result.potential = blend(chunk->fieldPhi);
			return result;
		}
	}
	float weights = 0.0f;
	for (int corner = 0; corner < 4; ++corner) {
		const int	dx = corner & 1;
		const int	dy = corner >> 1;
		const float weight = (dx ? tx : 1.0f - tx) * (dy ? ty : 1.0f - ty);
		if (weight <= 0.0f) continue;
		GravityField::Sample sample;
		if (!blockField(bx + dx, by + dy, sample)) continue;
		result.x += weight * sample.x;
		result.y += weight * sample.y;
		result.potential += weight * sample.potential;
		weights += weight;
	}
	if (weights <= 0.0f) return _gravity.at(x, y);
	result.x /= weights;
	result.y /= weights;
	result.potential /= weights;
	return result;
}

// Adds the uniform pull and turns a field sample into what a particle needs.
// Below the minimum pull there is no "down" and the particle floats.
World::LocalGravity World::gravityFrom(GravityField::Sample sample, float x,
									   float y) const noexcept {
	LocalGravity local;
	local.x = sample.x + _uniformX;
	local.y = sample.y + _uniformY;
	local.strength = std::hypot(local.x, local.y);
	local.hasDown = local.strength > 0.0f && local.strength >= _gMin;
	if (local.strength > 0.0f) {
		local.upX = -local.x / local.strength;
		local.upY = -local.y / local.strength;
		local.down = sectorOf(local.x, local.y);
	}
	const float potential =
		sample.potential - (x * _uniformX + y * _uniformY);
	// Δφ / sqrt(g · g_surface) is the exact radial distance for a point
	// mass and the plain height for uniform gravity.
	const float scale =
		std::sqrt(std::max(local.strength, 1e-3f) * std::max(_gSurface, 1e-3f));
	local.height =
		std::clamp((potential - _phiSurface) / scale, -1e6f, 1e6f);
	return local;
}

// Rounds the pull to one of 8 directions, but keeps last tick's direction
// while the pull is within 22.5° + _directionSlack of it, so a particle near
// 45° doesn't flip every tick.
int World::chooseDown(Particle &particle, float x, float y,
					  bool remember) const noexcept {
	int chosen = sectorOf(x, y);
	if (particle.hasDown() && particle.down() != chosen) {
		// Within 22.5° + slack of the old direction: compare cosines.
		static const float keep = std::cos(
			(22.5f + _directionSlack) * std::numbers::pi_v<float> / 180.0f);
		const int	old = particle.down();
		const float length = std::hypot(x, y);
		if (x * sectorX[old] + y * sectorY[old] >= keep * length) chosen = old;
	}
	if (remember) particle.setDown(chosen);
	return chosen;
}

World::LocalGravity World::localGravity(Particle &particle, bool remember) {
	const float x = particle.x + particle.offsetX;
	const float y = particle.y + particle.offsetY;
	if (!_fieldMode) {
		LocalGravity local;
		if (!_uniformOn) return local;
		local.x = _uniformX;
		local.y = _uniformY;
		local.strength = _uniformStrength;
		local.upX = -_downX;
		local.upY = -_downY;
		local.down = _uniformDown;
		local.hasDown = true;
		local.height = x * local.upX + y * local.upY - _ground;
		return local;
	}
	GravityField::Sample sample = sampleField(x, y);
	// A body's grains feel only its own gravity: the pull of the other
	// bodies moves the body as a whole.
	if (const Body *body = bodyOf(particle)) {
		sample.x -= body->accelerationX;
		sample.y -= body->accelerationY;
	}
	LocalGravity local = gravityFrom(sample, x, y);
	if (local.hasDown) local.down = chooseDown(particle, local.x, local.y, remember);
	return local;
}

// Forces model (M10): a liquid or gas particle's neighbour force joins its
// acceleration, and the rules' "down" becomes the direction of the total
// pull (gravity × gravityScale + force), so when the cell ahead is taken
// the old rules run relative to the force. Density swaps keep using the
// gravity alone (ScanState).
World &World::applyForce(StepContext &local, std::size_t index,
						 const Particle &particle) const {
	local.forceX = 0.0f;
	local.forceY = 0.0f;
	local.integrated = index < _pressured.size() && _pressured[index] != 0;
	if (index >= _forces.size()) return const_cast<World &>(*this);
	const Force &force = _forces[index];
	const Substance::Properties &properties =
		_materials.at(particle.material).getProperties();
	if ((force.x == 0.0f && force.y == 0.0f) ||
		properties.kind == Substance::Kind::Solid)
		return const_cast<World &>(*this);
	local.forceX = force.x;
	local.forceY = force.y;
	const float x = local.gravityX * properties.gravityScale + force.x;
	const float y = local.gravityY * properties.gravityScale + force.y;
	local.hasDown = x * x + y * y >= _gMin * _gMin && (x != 0.0f || y != 0.0f);
	if (local.hasDown) {
		const int sector = sectorOf(x, y);
		// fallDirection() flips "down" for buoyant materials; undo that here.
		local.down = properties.gravityScale < 0.0f ? (sector + 4) % 8 : sector;
	}
	return const_cast<World &>(*this);
}

World::LocalGravity World::gravityAtPoint(float x, float y) const {
	if (!_fieldMode) {
		LocalGravity local;
		if (!_uniformOn) return local;
		local.x = _uniformX;
		local.y = _uniformY;
		local.strength = _uniformStrength;
		local.upX = -_downX;
		local.upY = -_downY;
		local.down = _uniformDown;
		local.hasDown = true;
		local.height = x * local.upX + y * local.upY - _ground;
		return local;
	}
	return gravityFrom(sampleField(x, y), x, y);
}

// Fills the per-particle part of the context before its substance steps.
// displace() reads _downX/_downY, so they follow the particle being moved.
World &World::applyGravity(StepContext &local, Particle &particle) {
	const LocalGravity gravity = localGravity(particle, true);
	local.gravityX = gravity.x;
	local.gravityY = gravity.y;
	local.gravity = gravity.strength;
	local.upX = gravity.upX;
	local.upY = gravity.upY;
	local.down = gravity.down;
	local.hasDown = gravity.hasDown;
	local.height = gravity.height;
	ScanState *state = scanState();
	if (state == nullptr) {
		_hasDown = gravity.hasDown;
		_downX = -gravity.upX;
		_downY = -gravity.upY;
	} else {
		state->hasDown = gravity.hasDown;
		state->downX = -gravity.upX;
		state->downY = -gravity.upY;
	}
	return *this;
}

World &World::addAttractor(float x, float y, float mass) {
	_attractors.push_back(GravityField::Mass{x, y, mass});
	return wakeAll();
}

bool World::removeAttractorNear(float x, float y, float radius) {
	std::size_t best = _attractors.size();
	double		bestDistance = static_cast<double>(radius) * radius;
	for (std::size_t i = 0; i < _attractors.size(); ++i) {
		const double dx = _attractors[i].x - x;
		const double dy = _attractors[i].y - y;
		if (dx * dx + dy * dy <= bestDistance) {
			bestDistance = dx * dx + dy * dy;
			best = i;
		}
	}
	if (best == _attractors.size()) return false;
	_attractors.erase(_attractors.begin() + static_cast<long>(best));
	wakeAll();
	return true;
}

World &World::clearAttractors() {
	_attractors.clear();
	return wakeAll();
}

// Overlays: attractors (always), the quadtree, centres of mass, field
// arrows, and height contours with each banded gas's band shaded.
const World &World::drawGravity(const Settings &settings,
								raylib::Rectangle view, float zoom) const {
	const Settings::Render &render = settings.render;
	const float				line = 1.0f / zoom;
	for (const GravityField::Mass &attractor : _attractors) {
		const raylib::Vector2 at(static_cast<float>(attractor.x),
								 static_cast<float>(attractor.y));
		DrawRing(at, 5.0f / zoom, 7.0f / zoom, 0.0f, 360.0f, 24,
				 raylib::Color(255, 120, 220, 230));
		DrawLineEx(raylib::Vector2(at.x - 10 / zoom, at.y),
				   raylib::Vector2(at.x + 10 / zoom, at.y), line,
				   raylib::Color(255, 120, 220, 230));
		DrawLineEx(raylib::Vector2(at.x, at.y - 10 / zoom),
				   raylib::Vector2(at.x, at.y + 10 / zoom), line,
				   raylib::Color(255, 120, 220, 230));
	}
	const float originX = static_cast<float>(_gravity.getOriginX());
	const float originY = static_cast<float>(_gravity.getOriginY());
	if (render.showTree || render.showMassCentres)
		for (const GravityField::Node &node : _gravity.getNodes()) {
			const raylib::Rectangle area(originX + node.centreX - node.half,
										 originY + node.centreY - node.half,
										 node.half * 2, node.half * 2);
			if (!CheckCollisionRecs(area, view) || node.mass <= 0.0f) continue;
			const float pixels = node.half * 2 * zoom;
			if (render.showTree && pixels >= 3.0f)
				DrawRectangleLinesEx(area, line,
									 raylib::Color(120, 200, 255, 70));
			if (render.showMassCentres && pixels >= 40.0f && pixels < 400.0f)
				DrawCircleV(raylib::Vector2(originX + node.massX,
											originY + node.massY),
							std::max(2.0f, std::sqrt(pixels) * 0.3f) / zoom,
							raylib::Color(255, 220, 80, 200));
		}
	if (render.showBodies)
		for (std::size_t b = 0; b < _bodies.size(); ++b) {
			const Body &body = _bodies[b];
			if (body.mass <= 0.0) continue;
			const raylib::Vector2 at(static_cast<float>(body.x),
									 static_cast<float>(body.y));
			const raylib::Color colour(
				ColorFromHSV(std::fmod((b + 1) * 137.508f, 360.0f), 0.65f, 0.95f));
			DrawRing(at, body.radius - line, body.radius, 0.0f, 360.0f, 64,
					 colour);
			DrawCircleV(at, 3.0f / zoom, colour);
			DrawLineEx(at,
					   raylib::Vector2(at.x + body.velocityX, at.y + body.velocityY),
					   2.0f * line, colour);
		}
	if (!render.showField && !render.showBands) return *this;

	// Sample on a grid of blocks, coarser when zoomed out.
	float step = static_cast<float>(_blockSize);
	while (step * zoom < (render.showField ? 28.0f : 6.0f)) step *= 2.0f;
	const float left = std::floor(view.x / step) * step;
	const float top = std::floor(view.y / step) * step;
	const int	columns = static_cast<int>(view.width / step) + 2;
	const int	rows = static_cast<int>(view.height / step) + 2;
	if (columns * rows > 60000) return *this;
	std::vector<std::pair<float, raylib::Color>> bands;
	if (render.showBands)
		for (std::size_t m = 0; m < _materials.size(); ++m) {
			const Substance::Properties &p = _materials.at(m).getProperties();
			if (p.kind != Substance::Kind::Gas || !p.band) continue;
			bands.emplace_back(
				Gas::bandCentre(p, settings.atmosphere.airDensity,
								settings.atmosphere.scaleHeight),
				raylib::Color(p.color.r, p.color.g, p.color.b, 45));
		}
	const float thickness = std::max(1.0f, settings.atmosphere.bandThickness);
	constexpr float contour = 16.0f;
	std::vector<float> heights(static_cast<std::size_t>(columns) * rows, NAN);
	for (int r = 0; r < rows; ++r)
		for (int c = 0; c < columns; ++c) {
			const float x = left + (c + 0.5f) * step;
			const float y = top + (r + 0.5f) * step;
			if (_fieldMode) {
				const Chunk *chunk =
					findChunk(static_cast<std::int32_t>(std::floor(x)) >> _shift,
							  static_cast<std::int32_t>(std::floor(y)) >> _shift);
				if (chunk == nullptr || !chunk->hasField) continue;
			}
			const LocalGravity gravity = gravityAtPoint(x, y);
			heights[static_cast<std::size_t>(r) * columns + c] = gravity.height;
			if (render.showBands)
				for (const auto &[centre, color] : bands)
					if (std::abs(gravity.height - centre) < thickness * 0.5f)
						DrawRectangleRec(raylib::Rectangle(x - step / 2,
														   y - step / 2, step,
														   step),
										 color);
			if (render.showField && gravity.strength > 0.0f) {
				const float length =
					std::min(step * 0.8f,
							 step * 0.25f * std::log2(2.0f + gravity.strength));
				const raylib::Vector2 from(x, y);
				const raylib::Vector2 to(x - gravity.upX * length,
										 y - gravity.upY * length);
				const raylib::Color color = gravity.hasDown
												? raylib::Color(255, 255, 255, 150)
												: raylib::Color(255, 90, 90, 150);
				DrawLineEx(from, to, line * 1.5f, color);
				DrawCircleV(to, line * 2.0f, color);
			}
		}
	if (render.showBands)
		for (int r = 0; r < rows; ++r)
			for (int c = 0; c < columns; ++c) {
				const float h = heights[static_cast<std::size_t>(r) * columns + c];
				if (std::isnan(h)) continue;
				const float x = left + c * step;
				const float y = top + r * step;
				if (c + 1 < columns) {
					const float right =
						heights[static_cast<std::size_t>(r) * columns + c + 1];
					if (!std::isnan(right) &&
						std::floor(h / contour) != std::floor(right / contour))
						DrawLineEx(raylib::Vector2(x + step, y),
								   raylib::Vector2(x + step, y + step), line,
								   raylib::Color(255, 255, 255, 60));
				}
				if (r + 1 < rows) {
					const float below =
						heights[static_cast<std::size_t>(r + 1) * columns + c];
					if (!std::isnan(below) &&
						std::floor(h / contour) != std::floor(below / contour))
						DrawLineEx(raylib::Vector2(x, y + step),
								   raylib::Vector2(x + step, y + step), line,
								   raylib::Color(255, 255, 255, 60));
				}
			}
	return *this;
}

// An arrow per visible particle with a neighbour force, only once cells
// are big enough to tell apart. Length grows with the square root of the
// force: 10 cells/s2 is one cell, capped at three.
const World &World::drawForces(const Settings::Render &render,
							   raylib::Rectangle view, float zoom) const {
	if (!render.showForces || _forces.empty() || zoom < 6.0f) return *this;
	const std::int32_t left = static_cast<std::int32_t>(std::floor(view.x));
	const std::int32_t top = static_cast<std::int32_t>(std::floor(view.y));
	const std::int32_t right =
		static_cast<std::int32_t>(std::ceil(view.x + view.width));
	const std::int32_t bottom =
		static_cast<std::int32_t>(std::ceil(view.y + view.height));
	if (static_cast<std::int64_t>(right - left) * (bottom - top) > 200000)
		return *this;
	constexpr float		unit = 10.0f;
	constexpr float		maxLength = 3.0f;
	const float			line = 1.0f / zoom;
	const raylib::Color colour(255, 255, 255, 170);
	for (std::int32_t y = top; y < bottom; ++y)
		for (std::int32_t x = left; x < right; ++x) {
			const Chunk *chunk = findChunk(x >> _shift, y >> _shift);
			if (chunk == nullptr) continue;
			const std::int32_t index = chunk->cells[local(x, y)];
			if (index < 0 || static_cast<std::size_t>(index) >= _forces.size())
				continue;
			const Force	   &force = _forces[static_cast<std::size_t>(index)];
			const float		magnitude = std::hypot(force.x, force.y);
			if (magnitude <= 0.0f) continue;
			const Particle &particle = _particles[static_cast<std::size_t>(index)];
			const float		length =
				std::min(maxLength, std::sqrt(magnitude / unit)) / magnitude;
			const raylib::Vector2 from(particle.x + particle.offsetX,
									   particle.y + particle.offsetY);
			const raylib::Vector2 to(from.x + force.x * length,
									 from.y + force.y * length);
			DrawLineEx(from, to, line * 1.5f, colour);
			DrawCircleV(to, line * 2.0f, colour);
		}
	return *this;
}

bool World::isFieldMode() const noexcept {
	return _fieldMode;
}

const GravityField &World::getGravityField() const noexcept {
	return _gravity;
}

const std::vector<GravityField::Mass> &World::getAttractors() const noexcept {
	return _attractors;
}

std::size_t World::getFieldEvaluations() const noexcept {
	return _fieldEvaluations;
}

float World::getGravityMs() const noexcept {
	return _gravityMs;
}

float World::getSurfacePotential() const noexcept {
	return _phiSurface;
}

World &World::setFieldEvaluator(FieldEvaluator *evaluator) noexcept {
	_evaluator = evaluator;
	return *this;
}

const World::ComputeStatus &World::getComputeStatus() const noexcept {
	return _compute;
}
