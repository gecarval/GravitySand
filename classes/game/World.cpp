#include "World.hpp"

#include "Heatmap.hpp"
#include "Profiler.hpp"

#include <algorithm>
#include <atomic>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <functional>
#include <numbers>
#include <omp.h>

static std::uint64_t nextGeneration() noexcept {
	static std::atomic<std::uint64_t> counter{0};
	return ++counter;
}

static const raylib::Color worldColor(8, 10, 32, 255);

static std::string cpuOnlyReason(Settings::Compute mode) {
	switch (mode) {
	case Settings::Compute::Cpu:
		return "CPU (chosen)";
	case Settings::Compute::Gpu:
		return "CPU (no GPU path yet)";
	case Settings::Compute::Auto:
		break;
	}
	return "CPU (auto: no GPU path yet)";
}

World::World(const Settings::World &config, const MaterialRegistry &materials,
			 const ReactionTable *reactions)
	: _config(config), _materials(materials), _reactions(reactions),
	  _random(static_cast<std::uint64_t>(config.seed)),
	  _capacity(static_cast<std::size_t>(config.maxParticles)), _generation(0),
	  _shift(std::countr_zero(static_cast<unsigned>(config.getChunkCells()))),
	  _size(config.getChunkCells()), _mask(config.getChunkCells() - 1),
	  _parity(0), _chunkLimitHit(false), _awakeChunks(0), _stepped(0),
	  _sleepEnabled(true), _sleepTicks(10), _renderMode(0), _hasDown(false),
	  _downX(0.0f), _downY(0.0f), _ground(0.0f), _rateTimer(0.0f),
	  _clamped(0), _gravity(static_cast<float>(_blockSize)), _fieldMode(false),
	  _uniformOn(false), _uniformX(0.0f), _uniformY(0.0f),
	  _uniformStrength(0.0f), _uniformDown(2), _gMin(0.0f),
	  _phiSurface(0.0f), _gSurface(0.0f), _tick(0), _fieldEvaluations(0), _gravityMs(0.0f),
	  _blocks(config.getChunkCells() / _blockSize), _evaluator(nullptr), _heatEvaluator(nullptr),
	  _computeModes(), _gpuTree(false), _cpuTreeBuilt(false),
	  _treeOriginX(0.0), _treeOriginY(0.0),
	  _recording(false), _tracked(npos), _farLimit(1 << 20), _scanThreads(1),
	  _scanParallel(false), _bodiesLabelled(false), _labelTick(0),
	  _bodyMinCells(50), _pendingOrbit(false) {
	_generation = nextGeneration();
	_particles.reserve(_capacity);
	_isWater.assign(_materials.size(), 0);
	for (const char *name : {"Water", "Water vapour", "Cloud", "Ice", "Snow"}) {
		const std::size_t index = _materials.find(name);
		if (index != MaterialRegistry::npos) _isWater[index] = 1;
	}
	if (isFixed()) createFixedChunks();
	spawnPreset();
}

std::uint64_t World::key(std::int32_t chunkX, std::int32_t chunkY) noexcept {
	return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunkX))
			<< 32) |
		   static_cast<std::uint32_t>(chunkY);
}

World::ScanState *&World::scanState() noexcept {
	static thread_local ScanState *state = nullptr;
	return state;
}

// A one-chunk cache per thread, valid while the world's generation matches
// (no chunk freed since, and the same world), so scan and heat threads
// never share it.
Chunk *World::findChunk(std::int32_t chunkX, std::int32_t chunkY) const {
	struct Slot {
		std::uint64_t generation = 0;
		Chunk		 *chunk = nullptr;
	};
	static thread_local Slot slot;
	if (slot.generation == _generation && slot.chunk != nullptr &&
		slot.chunk->chunkX == chunkX && slot.chunk->chunkY == chunkY)
		return slot.chunk;
	const auto found = _chunks.find(key(chunkX, chunkY));
	if (found == _chunks.end()) return nullptr;
	slot = Slot{_generation, found->second.get()};
	return slot.chunk;
}

Chunk *World::chunkAt(std::int32_t x, std::int32_t y, bool create) {
	const std::int32_t chunkX = x >> _shift;
	const std::int32_t chunkY = y >> _shift;
	Chunk			  *chunk = findChunk(chunkX, chunkY);
	// The chunk map never grows during the scan (createScanRing() made the
	// chunks a particle can reach).
	if (chunk != nullptr || !create || scanState() != nullptr) return chunk;
	if (!canCreateChunk()) {
		_chunkLimitHit = true;
		return nullptr;
	}
	std::unique_ptr<Chunk> created =
		std::make_unique<Chunk>(chunkX, chunkY, _size);
	created->awake = _wakeTicks;
	Chunk *made = created.get();
	_chunks.emplace(key(chunkX, chunkY), std::move(created));
	return made;
}

std::size_t World::local(std::int32_t x, std::int32_t y) const noexcept {
	return (static_cast<std::size_t>(y & _mask) << _shift) |
		   static_cast<std::size_t>(x & _mask);
}

bool World::canCreateChunk() const noexcept {
	return !isFixed() &&
		   _chunks.size() < static_cast<std::size_t>(_config.maxChunks);
}

static std::int32_t wrapped(std::int32_t value, std::int32_t length) {
	const std::int32_t rest = value % length;
	return rest < 0 ? rest + length : rest;
}

// Where a move to (x, y) ends up: edge rules apply first in Fixed worlds,
// then the cell decides. A missing chunk is free while new ones can be made.
// Edge rules only: Blocked / Void, or Free with the coordinates wrapped.
World::Target World::edges(std::int32_t x, std::int32_t y) const {
	// Inside the world's rectangle no edge rule applies, in either mode.
	if (x >= 0 && y >= 0 && x < static_cast<std::int32_t>(_config.width) &&
		y < static_cast<std::int32_t>(_config.height))
		return Target{Cell::Free, x, y};
	if (isFixed()) {
		const std::int32_t width = static_cast<std::int32_t>(_config.width);
		const std::int32_t height = static_cast<std::int32_t>(_config.height);
		struct Axis {
			std::int32_t &value;
			std::int32_t  length;
			std::size_t	  low;
			std::size_t	  high;
		};
		const Axis axes[] = {
			{x, width, Settings::sideLeft, Settings::sideRight},
			{y, height, Settings::sideTop, Settings::sideBottom},
		};
		for (const Axis &axis : axes) {
			if (axis.value >= 0 && axis.value < axis.length) continue;
			const std::size_t side = axis.value < 0 ? axis.low : axis.high;
			switch (_config.getEdge(side)) {
			case Settings::Edge::Wall:
				return Target{Cell::Blocked, x, y};
			case Settings::Edge::Void:
				return Target{Cell::Void, x, y};
			case Settings::Edge::Wrap:
				axis.value = wrapped(axis.value, axis.length);
				break;
			}
		}
	}
	return Target{Cell::Free, x, y};
}

World::Target World::resolve(std::int32_t x, std::int32_t y) const {
	const Target target = edges(x, y);
	if (target.cell != Cell::Free) return target;
	const Chunk *chunk = findChunk(target.x >> _shift, target.y >> _shift);
	if (chunk == nullptr)
		return Target{canCreateChunk() && scanState() == nullptr ? Cell::Free
																 : Cell::Blocked,
					  target.x, target.y};
	return Target{chunk->cells[local(target.x, target.y)] < 0 ? Cell::Free
															  : Cell::Occupied,
				  target.x, target.y};
}

// A read further than _farLimit from the particle being stepped may land
// where another scan thread is writing, so it reads the occupancy at the
// start of the tick instead. Same rule with one thread or many, so the
// thread count never changes the result.
World::Cell World::probeFar(std::int32_t x, std::int32_t y, std::int32_t fromX,
							std::int32_t fromY) const {
	if (scanState() == nullptr ||
		(std::abs(x - fromX) <= _farLimit && std::abs(y - fromY) <= _farLimit))
		return probe(x, y);
	const Target target = edges(x, y);
	if (target.cell != Cell::Free) return target.cell;
	const Chunk *chunk = findChunk(target.x >> _shift, target.y >> _shift);
	if (chunk == nullptr) return Cell::Blocked;
	const std::size_t cell = local(target.x, target.y);
	if (chunk->snapshotTick != _tick)
		return chunk->cells[cell] < 0 ? Cell::Free : Cell::Occupied;
	return (chunk->snapshot[cell >> 6] >> (cell & 63)) & 1u ? Cell::Occupied
															: Cell::Free;
}

World &World::place(std::size_t index, std::int32_t x, std::int32_t y) {
	Chunk	 *chunk = chunkAt(x, y, true);
	Particle &particle = _particles[index];
	particle.x = x;
	particle.y = y;
	chunk->cells[local(x, y)] = static_cast<std::int32_t>(index);
	++chunk->count;
	chunk->changed = true;
	chunk->pixelsDirty = true;
	return wakeAround(x, y);
}

World &World::unplace(const Particle &particle) {
	Chunk *chunk = findChunk(particle.x >> _shift, particle.y >> _shift);
	chunk->cells[local(particle.x, particle.y)] = -1;
	--chunk->count;
	chunk->changed = true;
	chunk->pixelsDirty = true;
	return wakeAround(particle.x, particle.y);
}

World &World::wakeAround(std::int32_t x, std::int32_t y) {
	// Away from the chunk's border all 9 cells are in one chunk.
	const std::int32_t lx = x & _mask;
	const std::int32_t ly = y & _mask;
	if (lx > 0 && lx < _size - 1 && ly > 0 && ly < _size - 1) {
		const Chunk *chunk = findChunk(x >> _shift, y >> _shift);
		if (chunk == nullptr) return *this;
		const std::int32_t *row = chunk->cells.data() + ((ly - 1) << _shift) + lx;
		for (int dy = 0; dy < 3; ++dy, row += _size)
			for (int dx = -1; dx <= 1; ++dx)
				if (row[dx] >= 0) _particles[static_cast<std::size_t>(row[dx])].still = 0;
		return *this;
	}
	for (std::int32_t dy = -1; dy <= 1; ++dy)
		for (std::int32_t dx = -1; dx <= 1; ++dx) {
			const Chunk *chunk = findChunk((x + dx) >> _shift, (y + dy) >> _shift);
			if (chunk == nullptr) continue;
			const std::int32_t index = chunk->cells[local(x + dx, y + dy)];
			if (index >= 0) _particles[static_cast<std::size_t>(index)].still = 0;
		}
	return *this;
}

// A heavier particle sinks into a lighter fluid along gravity; a lighter one
// rises into a heavier fluid against it. The chance per try is
// 1 - lighter / heavier, so equal densities never swap.
bool World::displace(std::size_t index, const Target &target, int dx, int dy) {
	const ScanState *state = scanState();
	const bool		 hasDown = state != nullptr ? state->hasDown : _hasDown;
	const float		 downX = state != nullptr ? state->downX : _downX;
	const float		 downY = state != nullptr ? state->downY : _downY;
	if (!hasDown) return false;
	Chunk			  *targetChunk = findChunk(target.x >> _shift, target.y >> _shift);
	const std::size_t  other = static_cast<std::size_t>(
		 targetChunk->cells[local(target.x, target.y)]);
	Particle		  &mover = _particles[index];
	Particle		  &fluid = _particles[other];
	// The same material has the same density: it never swaps.
	if (mover.material == fluid.material) return false;
	const Substance::Properties &a = _materials.at(mover.material).getProperties();
	const Substance::Properties &b = _materials.at(fluid.material).getProperties();
	if (a.rigid || b.rigid || b.kind == Substance::Kind::Solid) return false;
	const float along = static_cast<float>(dx) * downX +
						static_cast<float>(dy) * downY;
	const bool sinks = a.density > b.density && along > 0.0f;
	const bool rises = a.density < b.density && along < 0.0f;
	if (!sinks && !rises) return false;
	const float heavier = std::max(a.density, b.density);
	const float chance =
		heavier > 0.0f ? 1.0f - std::min(a.density, b.density) / heavier : 0.0f;
	if (!random().chance(chance)) {
		mover.still = 0;
		return false;
	}
	const std::int32_t fromX = mover.x;
	const std::int32_t fromY = mover.y;
	Chunk			  *fromChunk = findChunk(fromX >> _shift, fromY >> _shift);
	fromChunk->cells[local(fromX, fromY)] = static_cast<std::int32_t>(other);
	targetChunk = findChunk(target.x >> _shift, target.y >> _shift);
	targetChunk->cells[local(target.x, target.y)] =
		static_cast<std::int32_t>(index);
	mover.x = target.x;
	mover.y = target.y;
	fluid.x = fromX;
	fluid.y = fromY;
	mover.velocityX *= chance;
	mover.velocityY *= chance;
	loseMomentum(fluid, fluid.velocityX, fluid.velocityY);
	fluid.velocityX = 0.0f;
	fluid.velocityY = 0.0f;
	fluid.state = static_cast<std::uint8_t>(
		(fluid.state & ~Particle::parityBit) | _parity);
	for (Chunk *chunk : {fromChunk, targetChunk}) {
		chunk->changed = true;
		chunk->pixelsDirty = true;
	}
	wakeAround(fromX, fromY);
	wakeAround(target.x, target.y);
	return true;
}

// Two different gases next to each other trade places, as often as their
// mix allows (M12 mixing). Same-material pairs and non-gas neighbours are
// left alone.
bool World::swapGas(std::size_t index, int dx, int dy) {
	Particle	&mover = _particles[index];
	const Target target = resolve(mover.x + dx, mover.y + dy);
	if (target.cell != Cell::Occupied) return false;
	Chunk *targetChunk = findChunk(target.x >> _shift, target.y >> _shift);
	const std::size_t other =
		static_cast<std::size_t>(targetChunk->cells[local(target.x, target.y)]);
	Particle &partner = _particles[other];
	if (partner.material == mover.material ||
		_materials.at(partner.material).getKind() != Substance::Kind::Gas ||
		!random().chance(_materials.mix(mover.material, partner.material)))
		return false;
	const std::int32_t fromX = mover.x;
	const std::int32_t fromY = mover.y;
	Chunk *fromChunk = findChunk(fromX >> _shift, fromY >> _shift);
	fromChunk->cells[local(fromX, fromY)] = static_cast<std::int32_t>(other);
	targetChunk->cells[local(target.x, target.y)] = static_cast<std::int32_t>(index);
	mover.x = target.x;
	mover.y = target.y;
	partner.x = fromX;
	partner.y = fromY;
	partner.state = static_cast<std::uint8_t>(
		(partner.state & ~Particle::parityBit) | _parity);
	for (Chunk *chunk : {fromChunk, targetChunk}) {
		chunk->changed = true;
		chunk->pixelsDirty = true;
	}
	wakeAround(fromX, fromY);
	wakeAround(target.x, target.y);
	return true;
}

World::Cell World::probe(std::int32_t x, std::int32_t y) const {
	return resolve(x, y).cell;
}

bool World::isBlocked(const Particle &particle, int direction) const {
	const Direction step = directionAt(direction);
	const Cell		cell = probe(particle.x + step.x, particle.y + step.y);
	return cell == Cell::Occupied || cell == Cell::Blocked;
}

World::Move World::tryMove(std::size_t index, int dx, int dy) {
	Particle	&particle = _particles[index];
	const Target target = resolve(particle.x + dx, particle.y + dy);
	switch (target.cell) {
	case Cell::Free:
		unplace(particle);
		place(index, target.x, target.y);
		return Move::Moved;
	case Cell::Void:
		remove(index);
		return Move::Removed;
	case Cell::Occupied:
		return displace(index, target, dx, dy) ? Move::Moved : Move::Blocked;
	default:
		return Move::Blocked;
	}
}

// One axis of one sub-step. Sub-steps are under a cell long, so a particle
// never skips over a cell.
World::Move World::axisStep(std::size_t index, float &offset, float &velocity,
							float step, int dx, int dy, float restitution) {
	const float next = offset + step;
	if (next >= 0.0f && next < 1.0f) {
		offset = next;
		return Move::Moved;
	}
	const bool solved = index < _pressured.size() && _pressured[index] != 0;
	if (solved) clearAhead(index, dx, dy);
	const Move move = tryMove(index, dx, dy);
	if (move == Move::Removed) return move;
	if (move == Move::Moved) {
		offset = std::clamp(next - static_cast<float>(dx + dy), 0.0f, _edge);
		return move;
	}
	offset = step > 0.0f ? _edge : 0.0f;
	// Solved liquid behind solved liquid keeps the part of its velocity
	// that the one ahead also has (the cell may empty later this tick) and
	// loses the rest a little at a time: a flow round a bend waits a few
	// ticks, while a swirl in a full box, which can't turn on a grid of
	// one particle per cell, dies out.
	if (solved) {
		const Particle &self = _particles[index];
		const Target	target = resolve(self.x + dx, self.y + dy);
		if (target.cell == Cell::Occupied) {
			const std::size_t other = static_cast<std::size_t>(
				findChunk(target.x >> _shift, target.y >> _shift)
					->cells[local(target.x, target.y)]);
			if (other < _pressured.size() && _pressured[other] != 0) {
				const Particle &moving = _particles[other];
				const float leaving = dx != 0 ? moving.velocityX : moving.velocityY;
				const float bound = step > 0.0f
										? std::clamp(leaving, 0.0f, velocity)
										: std::clamp(leaving, velocity, 0.0f);
				velocity = bound + (velocity - bound) * _blockedKeep;
				return move;
			}
			// Sleeping liquid in the way wakes, so it joins the solve.
			Particle &ahead = _particles[other];
			if (_sleepEnabled && ahead.still >= _sleepTicks &&
				_materials.at(ahead.material).getKind() ==
					Substance::Kind::Liquid) {
				ahead.still = 0;
				findChunk(target.x >> _shift, target.y >> _shift)->active = true;
			}
		}
	}
	velocity = -velocity * restitution;
	return move;
}

bool World::travel(std::size_t index, const StepContext &context,
				   const Substance::Properties &properties,
				   float accelerationX, float accelerationY, Direction *blocked) {
	Particle &particle = _particles[index];
	particle.velocityX += accelerationX * context.dt;
	particle.velocityY += accelerationY * context.dt;
	// Air resistance: quadratic drag over density, so the terminal speed
	// grows with sqrt(density) and stone outfalls sand, sand outfalls snow.
	// Gases float on their own rules. Applied implicitly, so it is stable.
	// Solved liquid moves by the pressure pass's velocity as it is.
	if (context.airResistance > 0.0f && !context.integrated &&
		properties.kind != Substance::Kind::Gas && properties.density > 0.0f) {
		const float speed =
			std::hypot(particle.velocityX, particle.velocityY);
		const float keep = 1.0f / (1.0f + context.airResistance * speed *
											  context.dt / properties.density);
		particle.velocityX *= keep;
		particle.velocityY *= keep;
	}
	if (properties.drag > 0.0f) {
		const float keep = std::max(0.0f, 1.0f - properties.drag * context.dt);
		particle.velocityX *= keep;
		particle.velocityY *= keep;
	}
	// A solved surface cell (air above) creeping below _surfaceCalmSpeed is
	// the jitter of a one-cell bump the grid can't flatten: damp it so the
	// pool can come to rest. Waves and splashes are faster and keep going.
	if (context.integrated &&
		probe(particle.x, particle.y - 1) == Cell::Free) {
		const float slow = particle.velocityX * particle.velocityX +
						   particle.velocityY * particle.velocityY;
		if (slow < _surfaceCalmSpeed * _surfaceCalmSpeed) {
			particle.velocityX *= _surfaceCalm;
			particle.velocityY *= _surfaceCalm;
		}
	}
	// Solved liquid stays awake by the speed the pressure pass gave it, not
	// what is left after a wall stopped it (a pool's floor row would doze
	// off and pin the pressure above it while the pool still settles).
	const float solved2 = particle.velocityX * particle.velocityX +
						  particle.velocityY * particle.velocityY;
	float		dx = particle.velocityX * context.dt;
	float		dy = particle.velocityY * context.dt;
	const float length = std::max(std::abs(dx), std::abs(dy));
	const float limit = static_cast<float>(context.maxCells);
	if (length > limit) {
		const float scale = limit / length;
		dx *= scale;
		dy *= scale;
		particle.velocityX *= scale;
		particle.velocityY *= scale;
	}
	const int steps =
		std::max(1, static_cast<int>(std::ceil(std::min(length, limit))));
	float stepX = dx / static_cast<float>(steps);
	float stepY = dy / static_cast<float>(steps);
	// Solved liquid loses the velocity into whatever blocks it.
	const float bounce = context.integrated ? 0.0f : properties.restitution;
	if (blocked != nullptr) *blocked = Direction{0, 0};
	for (int i = 0; i < steps && (stepX != 0.0f || stepY != 0.0f); ++i) {
		if (stepX != 0.0f) {
			const int  sign = stepX > 0.0f ? 1 : -1;
			const Move move = axisStep(index, particle.offsetX,
									   particle.velocityX, stepX, sign, 0, bounce);
			if (move == Move::Removed) return false;
			if (move == Move::Blocked) {
				stepX = 0.0f;
				if (blocked != nullptr) blocked->x = sign;
			}
		}
		if (stepY != 0.0f) {
			const int  sign = stepY > 0.0f ? 1 : -1;
			const Move move = axisStep(index, particle.offsetY,
									   particle.velocityY, stepY, 0, sign, bounce);
			if (move == Move::Removed) return false;
			if (move == Move::Blocked) {
				stepY = 0.0f;
				if (blocked != nullptr) blocked->y = sign;
			}
		}
	}
	// A tiny speed is noise for a particle that touches something, but a
	// grain alone in space must keep it, or a weak far pull never adds up.
	const bool slow = (particle.velocityX != 0.0f &&
					   std::abs(particle.velocityX) < _restSpeed) ||
					  (particle.velocityY != 0.0f &&
					   std::abs(particle.velocityY) < _restSpeed);
	if (slow && (properties.kind == Substance::Kind::Gas ||
				 touchesAnything(particle))) {
		if (std::abs(particle.velocityX) < _restSpeed) particle.velocityX = 0.0f;
		if (std::abs(particle.velocityY) < _restSpeed) particle.velocityY = 0.0f;
	}
	// Under neighbour forces a particle in a settled pool keeps a small
	// speed from forces that never quite balance on the grid; below
	// _forceWakeSpeed it may still fall asleep (changing cell, or a
	// neighbour moving, wakes it as usual).
	// Solved liquid has no such noise, and a slow flow (a U-tube nearly
	// level) must not stall, so its threshold is lower.
	const bool forced = context.forceX != 0.0f || context.forceY != 0.0f;
	const bool moving =
		context.integrated
			? solved2 >= _solvedWakeSpeed * _solvedWakeSpeed
			: (particle.velocityX != 0.0f || particle.velocityY != 0.0f) &&
				  (!forced || particle.velocityX * particle.velocityX +
									  particle.velocityY * particle.velocityY >=
								  _forceWakeSpeed * _forceWakeSpeed);
	if (moving) {
		findChunk(particle.x >> _shift, particle.y >> _shift)->active = true;
		particle.still = 0;
	}
	return true;
}

World &World::remove(std::size_t index) {
	// During the scan the slot stays until the pass ends (swap-remove would
	// move a particle another thread may be stepping).
	if (ScanState *state = scanState()) {
		unplace(_particles[index]);
		state->dead.push_back(index);
		return *this;
	}
	unplace(_particles[index]);
	++_layout;
	const std::size_t last = _particles.size() - 1;
	if (_tracked == index)
		_tracked = npos;
	else if (_tracked == last)
		_tracked = index;
	if (index != last) {
		_particles[index] = _particles[last];
		const Particle &moved = _particles[index];
		findChunk(moved.x >> _shift, moved.y >> _shift)
			->cells[local(moved.x, moved.y)] = static_cast<std::int32_t>(index);
	}
	_particles.pop_back();
	return *this;
}

World &World::keepAwake(std::size_t index) {
	Particle &particle = _particles[index];
	particle.still = 0;
	findChunk(particle.x >> _shift, particle.y >> _shift)->active = true;
	return *this;
}

Particle &World::particle(std::size_t index) noexcept {
	return _particles[index];
}

Random &World::random() noexcept {
	ScanState *state = scanState();
	return state != nullptr ? state->random : _random;
}

World::Spawn World::spawn(std::size_t material, std::int32_t x,
						  std::int32_t y, bool replace) {
	if (material >= _materials.size()) return Spawn::Outside;
	if (isFixed() && !contains(raylib::Vector2(x + 0.5f, y + 0.5f)))
		return Spawn::Outside;
	if (_recording) recordChunk(x >> _shift, y >> _shift);
	const Target target = resolve(x, y);
	if (target.cell == Cell::Blocked) {
		_chunkLimitHit = true;
		return Spawn::ChunkLimit;
	}
	if (target.cell == Cell::Occupied) {
		if (!replace) return Spawn::Occupied;
		remove(static_cast<std::size_t>(
			findChunk(x >> _shift, y >> _shift)->cells[local(x, y)]));
	}
	if (_particles.size() >= _capacity) return Spawn::PoolFull;

	const Substance &kind = _materials.at(material);
	Particle		particle{};
	particle.offsetX = _random.range(0.0f, _edge);
	particle.offsetY = _random.range(0.0f, _edge);
	particle.temperature = kind.getProperties().temperature;
	particle.life = kind.spawnLife(_random);
	particle.material = static_cast<std::uint16_t>(material);
	particle.shade = static_cast<std::uint8_t>(_random.below(256));
	particle.state = _parity;
	_particles.push_back(particle);
	place(_particles.size() - 1, x, y);
	chunkAt(x, y, false)->awake = _wakeTicks;
	return Spawn::Spawned;
}

bool World::erase(std::int32_t x, std::int32_t y) {
	if (isFixed() && !contains(raylib::Vector2(x + 0.5f, y + 0.5f)))
		return false;
	Chunk *chunk = findChunk(x >> _shift, y >> _shift);
	if (chunk == nullptr) return false;
	const std::int32_t index = chunk->cells[local(x, y)];
	if (index < 0) return false;
	if (_recording) recordChunk(x >> _shift, y >> _shift);
	remove(static_cast<std::size_t>(index));
	chunk->awake = _wakeTicks;
	return true;
}

World &World::createFixedChunks() {
	const std::int32_t columns =
		(static_cast<std::int32_t>(_config.width) + _size - 1) >> _shift;
	const std::int32_t rows =
		(static_cast<std::int32_t>(_config.height) + _size - 1) >> _shift;
	for (std::int32_t chunkY = 0; chunkY < rows; ++chunkY)
		for (std::int32_t chunkX = 0; chunkX < columns; ++chunkX) {
			std::unique_ptr<Chunk> chunk =
				std::make_unique<Chunk>(chunkX, chunkY, _size);
			chunk->awake = _wakeTicks;
			_chunks.emplace(key(chunkX, chunkY), std::move(chunk));
		}
	return *this;
}

World &World::fillRect(std::size_t material, raylib::Rectangle area) {
	if (material == MaterialRegistry::npos) return *this;
	const std::int32_t left = static_cast<std::int32_t>(std::floor(area.x));
	const std::int32_t top = static_cast<std::int32_t>(std::floor(area.y));
	const std::int32_t right =
		static_cast<std::int32_t>(std::floor(area.x + area.width));
	const std::int32_t bottom =
		static_cast<std::int32_t>(std::floor(area.y + area.height));
	for (std::int32_t y = top; y < bottom; ++y)
		for (std::int32_t x = left; x < right; ++x)
			spawn(material, x, y, false);
	return *this;
}

World &World::fillDisk(std::size_t material, raylib::Vector2 centre,
					   float inner, float outer) {
	if (material == MaterialRegistry::npos) return *this;
	const std::int32_t reach = static_cast<std::int32_t>(std::ceil(outer));
	const std::int32_t middleX = static_cast<std::int32_t>(centre.x);
	const std::int32_t middleY = static_cast<std::int32_t>(centre.y);
	for (std::int32_t dy = -reach; dy <= reach; ++dy)
		for (std::int32_t dx = -reach; dx <= reach; ++dx) {
			const float distance = static_cast<float>(dx * dx + dy * dy);
			if (distance >= inner * inner && distance < outer * outer)
				spawn(material, middleX + dx, middleY + dy, false);
		}
	return *this;
}

World &World::fillWhere(std::size_t material, raylib::Rectangle area,
						const std::function<bool(float, float)> &inside) {
	if (material == MaterialRegistry::npos) return *this;
	const std::int32_t left = static_cast<std::int32_t>(std::floor(area.x));
	const std::int32_t top = static_cast<std::int32_t>(std::floor(area.y));
	const std::int32_t right =
		static_cast<std::int32_t>(std::floor(area.x + area.width));
	const std::int32_t bottom =
		static_cast<std::int32_t>(std::floor(area.y + area.height));
	for (std::int32_t y = top; y < bottom; ++y)
		for (std::int32_t x = left; x < right; ++x)
			if (inside(x + 0.5f, y + 0.5f)) spawn(material, x, y, false);
	return *this;
}

// Starting scenes, laid out in the start area (the whole world when Fixed).
// The gravity each one needs is set by the app when the world starts.
World &World::spawnPreset() {
	const raylib::Rectangle area = getStartArea();
	const std::size_t		sand = _materials.find("Sand");
	const std::size_t		stone = _materials.find("Stone");
	const std::size_t		glass = _materials.find("Glass");
	const std::size_t		water = _materials.find("Water");
	const std::size_t		lava = _materials.find("Lava");
	const std::size_t		cloud = _materials.find("Cloud");
	const float				floor = area.y + area.height;
	const float				centreX = area.x + area.width / 2;
	const auto ground = [&](float depth) {
		constexpr float bed = 2.0f;
		fillRect(stone, raylib::Rectangle(area.x, floor - bed, area.width, bed));
		fillRect(sand, raylib::Rectangle(area.x, floor - depth, area.width,
										 depth - bed));
	};
	switch (_config.getPreset()) {
	case Settings::Preset::Empty:
		break;
	case Settings::Preset::FlatGround:
		ground(std::floor(area.height * 0.25f));
		break;
	case Settings::Preset::Planet: {
		const raylib::Vector2 centre(centreX, area.y + area.height / 2);
		const float radius = std::min(area.width, area.height) * 0.25f;
		fillDisk(stone, centre, 0.0f, radius);
		fillDisk(sand, centre, radius, radius * 1.25f);
		fillDisk(water, centre, radius * 1.25f, radius * 1.32f);
		break;
	}
	case Settings::Preset::Binary: {
		// Two planets; the first labelling sets them on a circular orbit.
		const float radius = std::min(area.width, area.height) * 0.12f;
		for (const float side : {-1.0f, 1.0f}) {
			const raylib::Vector2 centre(centreX + side * area.width * 0.15f,
										 area.y + area.height / 2);
			const float scale = side < 0.0f ? 1.0f : 0.7f;
			fillDisk(stone, centre, 0.0f, radius * scale);
			fillDisk(sand, centre, radius * scale, radius * scale * 1.25f);
			fillDisk(water, centre, radius * scale * 1.25f,
					 radius * scale * 1.32f);
		}
		_pendingOrbit = true;
		break;
	}
	case Settings::Preset::Hourglass: {
		// Two glass cones meeting at a two-cell neck, sand in the top one.
		const float top = area.y + area.height * 0.08f;
		const float bottom = area.y + area.height * 0.92f;
		const float middle = (top + bottom) / 2;
		const float wide = std::min(area.width * 0.2f, (bottom - top) * 0.4f);
		constexpr float neck = 1.5f;
		constexpr float wall = 2.0f;
		const auto half = [&](float y) {
			return neck + (wide - neck) * std::abs(y - middle) / (middle - top);
		};
		const raylib::Rectangle box(centreX - wide - wall - 1, top - wall,
									2 * (wide + wall + 1), bottom - top + 2 * wall);
		fillWhere(glass, box, [&](float x, float y) {
			const float d = std::abs(x - centreX);
			const bool	cap = (y < top && y >= top - wall) ||
							 (y > bottom && y <= bottom + wall);
			return (y >= top && y <= bottom && d >= half(y) &&
					d < half(y) + wall) ||
				   (cap && d < wide + wall);
		});
		fillWhere(sand, box, [&](float x, float y) {
			return y > top + 2 && y < middle - 4 &&
				   std::abs(x - centreX) < half(y) - 0.5f;
		});
		break;
	}
	case Settings::Preset::Volcano: {
		// A stone cone with a lava chamber and vent, and a lake beside it.
		const float depth = std::floor(area.height * 0.12f);
		ground(depth);
		const float base = floor - depth;
		const float height = area.height * 0.45f;
		const float halfWidth = area.width * 0.25f;
		const float peak = base - height;
		const raylib::Rectangle cone(centreX - halfWidth, peak, 2 * halfWidth,
									 height);
		fillWhere(stone, cone, [&](float x, float y) {
			return std::abs(x - centreX) < halfWidth * (y - peak) / height;
		});
		fillWhere(lava, cone, [&](float x, float y) {
			const float chamberY = base - height * 0.15f;
			const float dx = (x - centreX) / (halfWidth * 0.35f);
			const float dy = (y - chamberY) / (height * 0.12f);
			const bool	chamber = dx * dx + dy * dy < 1.0f;
			const bool	vent = std::abs(x - centreX) < 2.5f && y > peak + 3;
			return chamber || vent;
		});
		const float lakeLeft = centreX + halfWidth + 4;
		const float lakeWidth = area.x + area.width - lakeLeft;
		if (lakeWidth > 8)
			fillRect(water, raylib::Rectangle(lakeLeft, base - depth * 0.8f,
											  lakeWidth, depth * 0.8f));
		break;
	}
	case Settings::Preset::DamBreak: {
		// A tall block of water against the left wall, nothing holding it.
		const float depth = std::floor(area.height * 0.08f);
		fillRect(stone, raylib::Rectangle(area.x, floor - depth, area.width, depth));
		fillRect(water, raylib::Rectangle(area.x, area.y + area.height * 0.25f,
										  area.width * 0.2f,
										  area.height * 0.75f - depth));
		break;
	}
	case Settings::Preset::UTube: {
		// A stone U: water fills the left arm and the channel, so pressure
		// pushes the right arm up until both are level.
		const float	 armWidth = std::max(6.0f, std::floor(area.width * 0.06f));
		const float	 top = area.y + area.height * 0.15f;
		const float	 channelTop = area.y + area.height * 0.8f;
		const float	 channelBottom = area.y + area.height * 0.88f;
		const float	 leftArm = centreX - area.width * 0.2f;
		const float	 rightArm = centreX + area.width * 0.2f - armWidth;
		const auto	 hollow = [&](float x, float y) {
			 const bool arms = y >= top && y < channelTop &&
							   ((x >= leftArm && x < leftArm + armWidth) ||
								(x >= rightArm && x < rightArm + armWidth));
			 const bool channel = y >= channelTop && y < channelBottom &&
								  x >= leftArm && x < rightArm + armWidth;
			 return arms || channel;
		};
		const raylib::Rectangle block(leftArm - 4, top - 4,
									  rightArm + armWidth + 8 - leftArm,
									  channelBottom + 4 - (top - 4));
		fillWhere(stone, block, [&](float x, float y) { return !hollow(x, y); });
		fillWhere(water, block, [&](float x, float y) {
			return hollow(x, y) &&
				   (y >= channelTop || (x < leftArm + armWidth && y > top + (channelTop - top) * 0.3f));
		});
		break;
	}
	case Settings::Preset::GasChamber: {
		// A stone chamber full of vapour with a one-cell gap in its roof.
		const std::size_t vapour = _materials.find("Water vapour");
		const float		  left = area.x + area.width * 0.3f;
		const float		  right = area.x + area.width * 0.7f;
		const float		  top = area.y + area.height * 0.4f;
		const float		  bottom = area.y + area.height * 0.9f;
		const raylib::Rectangle box(left, top, right - left, bottom - top);
		const float		  gap = std::floor(centreX);
		fillWhere(stone, box, [&](float x, float y) {
			const bool wall = x < left + 2 || x >= right - 2 || y >= bottom - 2 ||
							  (y < top + 2 && std::floor(x) != gap);
			return wall;
		});
		fillWhere(vapour, box, [&](float x, float y) {
			return x >= left + 2 && x < right - 2 && y >= top + 2 && y < bottom - 2;
		});
		break;
	}
	case Settings::Preset::Rain: {
		// Ground and a pond, with a cloud layer up at the cloud band.
		const float depth = std::floor(area.height * 0.15f);
		ground(depth);
		fillRect(water, raylib::Rectangle(area.x + area.width * 0.6f,
										  floor - depth - 6, area.width * 0.25f,
										  6));
		const float cloudBase = std::max(area.y + 4, floor - depth - 90);
		fillRect(cloud, raylib::Rectangle(area.x + area.width * 0.15f,
										  cloudBase - 8, area.width * 0.7f, 8));
		break;
	}
	}
	return *this;
}

// The parts of a tick's context every particle shares. With n-body gravity
// or attractors the pull differs per particle and is filled in by
// applyGravity() during the scan; uniform gravity alone stays global.
StepContext World::contextFor(float dt, const Settings &settings) {
	const Settings::Gravity &gravity = settings.gravity;
	StepContext				 context{};
	context.dt = dt;
	context.maxCells = static_cast<int>(gravity.maxSpeed);
	context.airResistance = gravity.airResistance;
	context.down = 2;
	context.atmosphere = settings.atmosphere.enabled;
	context.airDensity = settings.atmosphere.airDensity;
	context.scaleHeight = settings.atmosphere.scaleHeight;
	context.stiffness = settings.atmosphere.stiffness;
	context.bandThickness = settings.atmosphere.bandThickness;
	context.forces = settings.fluids.getModel() == Settings::FluidModel::Forces;
	context.thermalKick = settings.fluids.thermalKick;
	_hasDown = false;
	_gMin = gravity.minimum;
	_computeModes = settings.compute;
	_compute.scanReason = cpuOnlyReason(_computeModes.getScan());
	_compute.reactionsReason = cpuOnlyReason(_computeModes.getReactions());
	_compute.bodiesReason = cpuOnlyReason(_computeModes.getBodies());
	_uniformOn = gravity.uniform && gravity.uniformStrength > 0.0f;
	_uniformX = 0.0f;
	_uniformY = 0.0f;
	_uniformStrength = 0.0f;
	if (_uniformOn) {
		const float radians =
			gravity.uniformAngle * std::numbers::pi_v<float> / 180.0f;
		_downX = std::cos(radians);
		_downY = std::sin(radians);
		_hasDown = true;
		_uniformStrength = gravity.uniformStrength;
		_uniformX = _downX * gravity.uniformStrength;
		_uniformY = _downY * gravity.uniformStrength;
		_uniformDown =
			static_cast<int>(std::lround(gravity.uniformAngle / 45.0f));
		_uniformDown = ((_uniformDown % 8) + 8) % 8;
		context.gravity = gravity.uniformStrength;
		context.gravityX = _uniformX;
		context.gravityY = _uniformY;
		context.upX = -_downX;
		context.upY = -_downY;
		context.down = _uniformDown;
		context.hasDown = true;
	}
	_fieldMode = gravity.nbody || !_attractors.empty();
	if (_fieldMode) {
		prepareGravity(settings);
		return context;
	}
	const bool needsGround =
		context.atmosphere ||
		(settings.thermal.enabled && settings.thermal.lapseRate > 0.0f) ||
		(settings.thermal.reactions && _reactions != nullptr);
	if (_uniformOn && needsGround)
		_ground = groundHeight(context.upX, context.upY);
	context.ground = _ground;
	return context;
}

static bool isGas(const MaterialRegistry &materials, const Particle &particle) {
	return materials.at(particle.material).getKind() == Substance::Kind::Gas;
}

// The height of the ground along "up": a high percentile of everything that
// isn't gas, so a few grains in the air don't lift the whole atmosphere.
float World::groundHeight(float upX, float upY) const {
	PROFILE_ZONE("groundHeight");
	float lowest = 0.0f;
	float highest = 0.0f;
	bool  any = false;
	for (const Particle &particle : _particles) {
		if (isGas(_materials, particle)) continue;
		const float height = (particle.x + 0.5f) * upX + (particle.y + 0.5f) * upY;
		lowest = any ? std::min(lowest, height) : height;
		highest = any ? std::max(highest, height) : height;
		any = true;
	}
	if (!any) {
		if (!isFixed()) return 0.0f;
		float floor = 0.0f;
		bool  first = true;
		for (float x : {0.0f, _config.width})
			for (float y : {0.0f, _config.height}) {
				const float height = x * upX + y * upY;
				floor = first ? height : std::min(floor, height);
				first = false;
			}
		return floor;
	}
	if (highest - lowest < 1.0f) return highest;
	std::array<std::size_t, _groundBins> bins{};
	std::size_t							 total = 0;
	const float scale = (_groundBins - 1) / (highest - lowest);
	for (const Particle &particle : _particles) {
		if (isGas(_materials, particle)) continue;
		const float height = (particle.x + 0.5f) * upX + (particle.y + 0.5f) * upY;
		++bins[static_cast<std::size_t>((height - lowest) * scale)];
		++total;
	}
	const std::size_t wanted =
		static_cast<std::size_t>(static_cast<float>(total) * _groundPercentile);
	std::size_t seen = 0;
	for (std::size_t bin = 0; bin < bins.size(); ++bin) {
		seen += bins[bin];
		if (seen >= wanted) return lowest + static_cast<float>(bin + 1) / scale;
	}
	return highest;
}

// Chunks by row, then column: the hash map's order depends on its history,
// and anything summed or scanned across chunks must not, or a loaded world
// would drift from the one that was saved.
std::vector<Chunk *> World::sortedChunks() const {
	std::vector<Chunk *> chunks;
	chunks.reserve(_chunks.size());
	for (const auto &[id, chunk] : _chunks) chunks.push_back(chunk.get());
	std::sort(chunks.begin(), chunks.end(), [](const Chunk *a, const Chunk *b) {
		return a->chunkY != b->chunkY ? a->chunkY < b->chunkY
									  : a->chunkX < b->chunkX;
	});
	return chunks;
}

// Downstream chunks go first, so a falling column moves as one piece. With
// a gravity field "downstream" is the lower potential at the chunk centre.
std::vector<Chunk *>
World::awakeChunksInOrder(const StepContext &context) const {
	std::vector<Chunk *> chunks = sortedChunks();
	std::erase_if(chunks, [](const Chunk *chunk) { return chunk->awake <= 0; });
	if (_fieldMode) {
		const float half = static_cast<float>(_size) * 0.5f;
		std::vector<std::pair<float, Chunk *>> keyed;
		keyed.reserve(chunks.size());
		for (Chunk *chunk : chunks)
			keyed.emplace_back(
				sampleField(static_cast<float>(chunk->chunkX * _size) + half,
							static_cast<float>(chunk->chunkY * _size) + half)
					.potential,
				chunk);
		std::stable_sort(keyed.begin(), keyed.end(),
						 [](const auto &a, const auto &b) {
							 return a.first < b.first;
						 });
		for (std::size_t i = 0; i < keyed.size(); ++i)
			chunks[i] = keyed[i].second;
		return chunks;
	}
	if (!context.hasDown) return chunks;
	const float gx = context.gravityX;
	const float gy = context.gravityY;
	std::stable_sort(chunks.begin(), chunks.end(),
			  [gx, gy](const Chunk *a, const Chunk *b) {
				  return a->chunkX * gx + a->chunkY * gy >
						 b->chunkX * gx + b->chunkY * gy;
			  });
	return chunks;
}

// Cells are visited from the downstream side, with the cross direction
// flipped every tick so piles don't lean one way. A particle that moves into
// a cell visited later is skipped by its parity bit. Sleeping particles
// are skipped too.
World &World::scan(Chunk &chunk, const StepContext &context) {
	int	 scanDown = context.down;
	bool scanHasDown = context.hasDown;
	if (_fieldMode) {
		const float			half = static_cast<float>(_size) * 0.5f;
		const LocalGravity centre = gravityAtPoint(
			static_cast<float>(chunk.chunkX * _size) + half,
			static_cast<float>(chunk.chunkY * _size) + half);
		scanDown = centre.down;
		scanHasDown = centre.hasDown;
	}
	const Direction down =
		scanHasDown ? directionAt(scanDown) : Direction{0, 1};
	StepContext local = context;
	scanState()->chunk = &chunk;
	scanState()->context = &context;
	const bool rows = std::abs(down.y) >= std::abs(down.x);
	const int  majorSign = rows ? down.y : down.x;
	const bool majorFromEnd = majorSign > 0;
	const bool minorForward = _parity != 0;
	for (int a = 0; a < _size; ++a) {
		const int major = majorFromEnd ? _size - 1 - a : a;
		for (int b = 0; b < _size; ++b) {
			const int		  minor = minorForward ? b : _size - 1 - b;
			const int		  lx = rows ? minor : major;
			const int		  ly = rows ? major : minor;
			const std::size_t cell =
				(static_cast<std::size_t>(ly) << _shift) |
				static_cast<std::size_t>(lx);
			const std::int32_t index = chunk.cells[cell];
			if (index < 0) continue;
			Particle &particle = _particles[static_cast<std::size_t>(index)];
			if ((particle.state & Particle::parityBit) == _parity) continue;
			particle.state = static_cast<std::uint8_t>(
				(particle.state & ~Particle::parityBit) | _parity);
			stepOne(static_cast<std::size_t>(index), local);
		}
	}
	return *this;
}

World &World::stepOne(std::size_t index, StepContext &local) {
	Particle &particle = _particles[index];
	if (_sleepEnabled && particle.still >= _sleepTicks) return *this;
	if (particle.still < 255) ++particle.still;
	ScanState &state = *scanState();
	++state.stepped;
	applyGravity(local, particle);
	if (!_forces.empty()) applyForce(local, index, particle);
	if (particle.body == 0) {
		_materials.at(particle.material).step(*this, index, local);
		return *this;
	}
	// Whatever a body's grain gains or loses here (its own body's
	// gravity, landing, crumbling, friction) is the body's in
	// return, so its momentum stays when grains fuse into it.
	const float		  inX = particle.velocityX;
	const float		  inY = particle.velocityY;
	const std::size_t dead = state.dead.size();
	_materials.at(particle.material).step(*this, index, local);
	if (state.dead.size() != dead) return *this;
	loseMomentum(particle, inX - particle.velocityX, inY - particle.velocityY);
	return *this;
}

// A solved liquid particle moving into a cell held by another solved one
// that hasn't stepped yet steps that one first, so a body of liquid moves
// as one whatever the scan order (a column rising from the bottom up).
// Only cells of the chunk being scanned, so writes stay within its reach.
World &World::clearAhead(std::size_t index, int dx, int dy) {
	ScanState *state = scanState();
	if (state == nullptr || state->chunk == nullptr ||
		state->depth >= _aheadDepth)
		return *this;
	const Particle	  &mover = _particles[index];
	const std::int32_t x = mover.x + dx;
	const std::int32_t y = mover.y + dy;
	if ((x >> _shift) != state->chunk->chunkX ||
		(y >> _shift) != state->chunk->chunkY)
		return *this;
	const std::int32_t other = state->chunk->cells[local(x, y)];
	if (other < 0) return *this;
	const std::size_t ahead = static_cast<std::size_t>(other);
	Particle		 &next = _particles[ahead];
	if (ahead >= _pressured.size() || _pressured[ahead] == 0 ||
		(next.state & Particle::parityBit) == _parity)
		return *this;
	next.state = static_cast<std::uint8_t>(
		(next.state & ~Particle::parityBit) | _parity);
	const bool	hasDown = state->hasDown;
	const float downX = state->downX;
	const float downY = state->downY;
	StepContext local = *state->context;
	++state->depth;
	stepOne(ahead, local);
	--state->depth;
	state->hasDown = hasDown;
	state->downX = downX;
	state->downY = downY;
	return *this;
}

// Infinite worlds: the chunks next to awake, non-empty chunks exist before
// the scan, since the chunk map can't grow while threads read it. They start
// asleep, so the ring doesn't spread.
World &World::createScanRing() {
	std::vector<std::pair<std::int32_t, std::int32_t>> missing;
	for (const Chunk *chunk : sortedChunks()) {
		if (chunk->awake <= 0 || chunk->count == 0) continue;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
				if (findChunk(chunk->chunkX + dx, chunk->chunkY + dy) == nullptr)
					missing.emplace_back(chunk->chunkX + dx, chunk->chunkY + dy);
	}
	for (const auto &[chunkX, chunkY] : missing) {
		if (findChunk(chunkX, chunkY) != nullptr) continue;
		if (!canCreateChunk()) {
			_chunkLimitHit = true;
			break;
		}
		_chunks.emplace(key(chunkX, chunkY),
						std::make_unique<Chunk>(chunkX, chunkY, _size));
	}
	return *this;
}

// Occupancy bits of the awake chunks and their neighbours (the only places
// written this tick), for probeFar().
World &World::takeSnapshots() {
	const std::size_t words = (static_cast<std::size_t>(_size) * _size + 63) / 64;
	const auto		  take = [this, words](Chunk *chunk) {
		 if (chunk == nullptr || chunk->snapshotTick == _tick) return;
		 chunk->snapshot.assign(words, 0);
		 for (std::size_t cell = 0; cell < chunk->cells.size(); ++cell)
			 if (chunk->cells[cell] >= 0)
				 chunk->snapshot[cell >> 6] |= std::uint64_t{1} << (cell & 63);
		 chunk->snapshotTick = _tick;
	};
	for (Chunk *chunk : sortedChunks()) {
		if (chunk->awake <= 0) continue;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
				take(findChunk(chunk->chunkX + dx, chunk->chunkY + dy));
	}
	return *this;
}

// Removals deferred during a pass, highest index first: every slot above
// the one being filled is already gone, so the particle moved down is alive.
World &World::eraseDead(std::vector<std::size_t> &dead) {
	if (!dead.empty()) ++_layout;
	std::sort(dead.begin(), dead.end(), std::greater<>());
	dead.erase(std::unique(dead.begin(), dead.end()), dead.end());
	for (std::size_t index : dead) {
		const std::size_t last = _particles.size() - 1;
		if (_tracked == index)
			_tracked = npos;
		else if (_tracked == last)
			_tracked = index;
		if (index != last) {
			_particles[index] = _particles[last];
			const Particle &moved = _particles[index];
			findChunk(moved.x >> _shift, moved.y >> _shift)
				->cells[local(moved.x, moved.y)] = static_cast<std::int32_t>(index);
			// Later passes of this tick still read these by index.
			if (last < _pressured.size()) _pressured[index] = _pressured[last];
			if (last < _forces.size()) _forces[index] = _forces[last];
		}
		_particles.pop_back();
	}
	return *this;
}

// Chunks in four checkerboard passes. Chunks of one pass are two chunks
// apart and a particle writes at most _farLimit cells from itself, so when
// 2 * _farLimit fits in a chunk they never touch the same cells and run in
// parallel. Each chunk has its own random stream seeded by (seed, tick,
// chunk) and removals wait for the end of the pass, so the result is the
// same for any number of threads.
World &World::scanAll(const StepContext &context, const Settings &settings) {
	PROFILE_ZONE("scan");
	int fluidity = 0;
	for (std::size_t m = 0; m < _materials.size(); ++m)
		fluidity = std::max(fluidity, _materials.at(m).getProperties().fluidity);
	_farLimit = context.maxCells + fluidity + 4;
	_scanThreads = settings.time.threads >= 1.0f
					   ? static_cast<int>(settings.time.threads)
					   : omp_get_max_threads();
	bool safe = 2 * _farLimit <= _size;
	if (isFixed()) {
		const std::int32_t pair = 2 * _size;
		const bool wrapX = _config.getEdge(Settings::sideLeft) == Settings::Edge::Wrap ||
						   _config.getEdge(Settings::sideRight) == Settings::Edge::Wrap;
		const bool wrapY = _config.getEdge(Settings::sideTop) == Settings::Edge::Wrap ||
						   _config.getEdge(Settings::sideBottom) == Settings::Edge::Wrap;
		if (wrapX && static_cast<std::int32_t>(_config.width) % pair != 0) safe = false;
		if (wrapY && static_cast<std::int32_t>(_config.height) % pair != 0) safe = false;
	} else {
		createScanRing();
	}
	takeSnapshots();
	const std::vector<Chunk *> awake = awakeChunksInOrder(context);
	const std::uint64_t		   seed = static_cast<std::uint64_t>(_config.seed);
	_scanParallel = false;
	for (int pass = 0; pass < 4; ++pass) {
		std::vector<Chunk *> chunks;
		for (Chunk *chunk : awake)
			if (((chunk->chunkX & 1) | ((chunk->chunkY & 1) << 1)) == pass)
				chunks.push_back(chunk);
		if (chunks.empty()) continue;
		std::vector<ScanState> states(chunks.size());
		for (std::size_t i = 0; i < chunks.size(); ++i)
			states[i].random.reseed(
				seed * 0x9E3779B97F4A7C15ull ^ _tick * 0xD1B54A32D192ED03ull ^
				(static_cast<std::uint64_t>(static_cast<std::uint32_t>(chunks[i]->chunkX))
				 << 32) ^
				static_cast<std::uint32_t>(chunks[i]->chunkY));
		const bool parallel = safe && _scanThreads > 1 && chunks.size() > 1;
		_scanParallel = _scanParallel || parallel;
		const long count = static_cast<long>(chunks.size());
#pragma omp parallel for schedule(dynamic, 1) num_threads(_scanThreads) if (parallel)
		for (long i = 0; i < count; ++i) {
			scanState() = &states[static_cast<std::size_t>(i)];
			scan(*chunks[static_cast<std::size_t>(i)], context);
			scanState() = nullptr;
		}
		std::vector<std::size_t> dead;
		for (const ScanState &state : states) {
			_stepped += state.stepped;
			dead.insert(dead.end(), state.dead.begin(), state.dead.end());
		}
		eraseDead(dead);
	}
	return *this;
}

int World::getScanThreads() const noexcept {
	return _scanThreads;
}

bool World::wasScanParallel() const noexcept {
	return _scanParallel;
}

// Puts the particle array in chunk order, then cell order, so the passes
// that go from cells to particles (scan, heat, labelling) read memory
// nearly in sequence instead of jumping around a long-shuffled array.
// Each chunk copies its own particles to its offset, in parallel; the
// order is fixed, so threads don't change the result.
World &World::sortParticles() {
	PROFILE_ZONE("sortParticles");
	const std::vector<Chunk *> chunks = sortedChunks();
	std::vector<std::size_t>   offset(chunks.size() + 1, 0);
	for (std::size_t c = 0; c < chunks.size(); ++c)
		offset[c + 1] = offset[c] + static_cast<std::size_t>(chunks[c]->count.load());
	if (offset.back() != _particles.size()) return *this; // counts out of step
	std::vector<Particle> sorted(_particles.size());
	std::vector<std::size_t> tracked(chunks.size(), npos);
	const long				 jobs = static_cast<long>(chunks.size());
#pragma omp parallel for schedule(dynamic, 1) if (jobs > 1)
	for (long c = 0; c < jobs; ++c) {
		Chunk	   *chunk = chunks[static_cast<std::size_t>(c)];
		std::size_t next = offset[static_cast<std::size_t>(c)];
		for (std::int32_t &cell : chunk->cells) {
			if (cell < 0) continue;
			const std::size_t index = static_cast<std::size_t>(cell);
			if (index == _tracked) tracked[static_cast<std::size_t>(c)] = next;
			sorted[next] = _particles[index];
			cell = static_cast<std::int32_t>(next++);
		}
	}
	_particles.swap(sorted);
	if (_tracked != npos) {
		_tracked = npos;
		for (const std::size_t at : tracked)
			if (at != npos) _tracked = at;
	}
	++_layout;
	return *this;
}

World &World::step(float dt, const Settings &settings) {
	_parity ^= 1;
	_stepped = 0;
	++_tick;
	_sleepEnabled = settings.time.particleSleep;
	_sleepTicks = static_cast<std::uint8_t>(settings.time.sleepTicks);
	PROFILE_ZONE("World::step");
	using Clock = std::chrono::steady_clock;
	const auto since = [](Clock::time_point start) {
		return std::chrono::duration<float, std::milli>(Clock::now() - start)
			.count();
	};
	const Clock::time_point start = Clock::now();
	Clock::time_point		phase = start;
	if (_tick % _sortTicks == 0 && _particles.size() >= _sortMinParticles)
		sortParticles();
	const StepContext		context = contextFor(dt, settings);
	_timings.gravity = since(phase);
	phase = Clock::now();
	updateBodies(context, settings);
	_timings.bodies = since(phase);
	phase = Clock::now();
	computeForces(context, settings);
	_timings.forces = since(phase);
	phase = Clock::now();
	solvePressure(context, settings);
	_timings.pressure = since(phase);
	phase = Clock::now();
	scanAll(context, settings);
	applyBodyLoss();
	_timings.scan = since(phase);
	phase = Clock::now();
	{
		PROFILE_ZONE("heat");
		diffuseHeat(context, settings.thermal);
	}
	_timings.heat = since(phase);
	phase = Clock::now();
	{
		PROFILE_ZONE("reactions");
		react(context, settings.thermal);
	}
	_timings.reactions = since(phase);
	phase = Clock::now();
	{
		PROFILE_ZONE("settle");
		if (!isFixed()) despawnFar();
		settleChunks();
	}
	_timings.settle = since(phase);
	_timings.total = since(start);
	recordTracked();
	PROFILE_PLOT("particles", static_cast<int64_t>(_particles.size()));
	PROFILE_PLOT("stepped", static_cast<int64_t>(_stepped));
	return *this;
}

const World::Timings &World::getTimings() const noexcept {
	return _timings;
}

World &World::despawnFar() {
	if (_particles.empty()) return *this;
	double sumX = 0.0;
	double sumY = 0.0;
	for (const Particle &particle : _particles) {
		sumX += particle.x;
		sumY += particle.y;
	}
	const double count = static_cast<double>(_particles.size());
	std::vector<std::pair<double, double>> centres;
	for (const Body &body : _bodies)
		if (body.mass > 0.0) centres.emplace_back(body.x, body.y);
	if (centres.empty()) centres.emplace_back(sumX / count, sumY / count);
	const double limit =
		static_cast<double>(_config.despawnDistance) * _config.despawnDistance;
	for (std::size_t i = _particles.size(); i-- > 0;) {
		double nearest = limit + 1.0;
		for (const auto &[x, y] : centres) {
			const double dx = _particles[i].x - x;
			const double dy = _particles[i].y - y;
			nearest = std::min(nearest, dx * dx + dy * dy);
		}
		if (nearest > limit) remove(i);
	}
	return *this;
}

// Chunks where something changed wake themselves and their neighbours;
// chunks with moving particles stay awake; the rest count down to sleep.
World &World::settleChunks() {
	std::vector<Chunk *> changed;
	for (const auto &[id, chunk] : _chunks) {
		if (chunk->awake == 1) chunk->pixelsDirty = true;
		if (chunk->awake > 0) --chunk->awake;
		if (chunk->active) chunk->awake = _wakeTicks;
		if (chunk->changed) changed.push_back(chunk.get());
		chunk->active = false;
		chunk->changed = false;
	}
	for (Chunk *chunk : changed)
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx) {
				Chunk *near = findChunk(chunk->chunkX + dx, chunk->chunkY + dy);
				if (near != nullptr) near->awake = _wakeTicks;
			}
	_awakeChunks = 0;
	std::vector<std::uint64_t> empty;
	for (const auto &[id, chunk] : _chunks) {
		if (chunk->awake > 0) {
			++_awakeChunks;
			chunk->pixelsDirty = true;
		}
		chunk->emptyTicks = chunk->count == 0 ? chunk->emptyTicks + 1 : 0;
		if (!isFixed() && chunk->emptyTicks > _freeAfterTicks)
			empty.push_back(id);
	}
	for (std::uint64_t id : empty) {
		const auto found = _chunks.find(id);
		if (found->second->slot >= 0) _freeSlots.push_back(found->second->slot);
		_chunks.erase(found);
	}
	if (!empty.empty()) _generation = nextGeneration();
	if (_chunkLimitHit && canCreateChunk()) _chunkLimitHit = false;
	return *this;
}

World &World::wakeAll() {
	for (const auto &[id, chunk] : _chunks) {
		chunk->awake = _wakeTicks;
		chunk->heat = _heatTicks;
	}
	for (Particle &particle : _particles) particle.still = 0;
	return redrawAll();
}

World &World::redrawAll() {
	for (const auto &[id, chunk] : _chunks) chunk->pixelsDirty = true;
	return *this;
}

bool World::isAsleep(const Particle &particle) const noexcept {
	return _sleepEnabled && particle.still >= _sleepTicks;
}

raylib::Color World::pixelFor(const Chunk &chunk, const Particle &particle) const {
	const Substance &substance = _materials.at(particle.material);
	switch (static_cast<Settings::RenderMode>(_renderMode)) {
	case Settings::RenderMode::Temperature:
		return Heatmap::sample(Heatmap::temperature(particle.temperature));
	case Settings::RenderMode::Velocity:
		return Heatmap::sample(Heatmap::speed(std::hypot(
			particle.velocityX, particle.velocityY)));
	case Settings::RenderMode::Density:
		return Heatmap::sample(
			Heatmap::density(substance.getProperties().density));
	case Settings::RenderMode::Body: {
		const raylib::Color base = substance.colorOf(particle);
		if (particle.body == 0)
			return raylib::Color(base.r / 5, base.g / 5, base.b / 5, 255);
		const float hue = std::fmod(particle.body * 137.508f, 360.0f);
		return raylib::Color(ColorFromHSV(hue, 0.65f, 0.95f));
	}
	case Settings::RenderMode::Sleeping: {
		const bool asleep = chunk.awake == 0 || isAsleep(particle);
		const raylib::Color base = substance.colorOf(particle);
		return asleep ? raylib::Color(base.r / 4, base.g / 4, base.b / 4, 255)
					  : raylib::Color(80, 230, 110, 255);
	}
	case Settings::RenderMode::Pressure: {
		// The liquid's solved pressure (M11); everything else dim.
		const std::size_t cell = local(particle.x, particle.y);
		if (substance.getKind() == Substance::Kind::Liquid &&
			cell < chunk.pressure.size())
			return Heatmap::sample(Heatmap::pressure(chunk.pressure[cell]));
		const raylib::Color base = substance.colorOf(particle);
		return raylib::Color(base.r / 5, base.g / 5, base.b / 5, 255);
	}
	case Settings::RenderMode::Force: {
		const std::size_t index =
			static_cast<std::size_t>(&particle - _particles.data());
		if (index < _forces.size())
			return Heatmap::sample(Heatmap::force(
				std::hypot(_forces[index].x, _forces[index].y)));
		const raylib::Color base = substance.colorOf(particle);
		return raylib::Color(base.r / 5, base.g / 5, base.b / 5, 255);
	}
	case Settings::RenderMode::Material:
		break;
	}
	return substance.colorOf(particle);
}

// Colours a chunk's cells (CPU only, so dirty chunks run in parallel).
void World::colourPixels(Chunk &chunk) const {
	chunk.pixels.resize(chunk.cells.size());
	for (std::size_t i = 0; i < chunk.cells.size(); ++i) {
		const std::int32_t index = chunk.cells[i];
		chunk.pixels[i] =
			index < 0 ? BLANK
					  : pixelFor(chunk, _particles[static_cast<std::size_t>(index)]);
	}
	chunk.pixelsDirty = false;
}

// Where a slot sits in its atlas, inset by a hundredth of a texel so
// nearest sampling at the quad's edge never reads the next slot.
raylib::Rectangle World::atlasSource(int slot) const noexcept {
	const int	perRow = _atlasSize / _size;
	const int	local = slot % (perRow * perRow);
	const float inset = 0.01f;
	return raylib::Rectangle(static_cast<float>((local % perRow) * _size) + inset,
							 static_cast<float>((local / perRow) * _size) + inset,
							 static_cast<float>(_size) - 2.0f * inset,
							 static_cast<float>(_size) - 2.0f * inset);
}

// Copies a chunk's pixels into its atlas slot (GL, main thread only).
World &World::uploadPixels(Chunk &chunk) {
	PROFILE_ZONE("uploadPixels");
	const int perAtlas = (_atlasSize / _size) * (_atlasSize / _size);
	if (chunk.slot < 0) {
		if (!_freeSlots.empty()) {
			chunk.slot = _freeSlots.back();
			_freeSlots.pop_back();
		} else {
			chunk.slot = _nextSlot++;
		}
	}
	while (static_cast<int>(_atlases.size()) <= chunk.slot / perAtlas) {
		Image blank = GenImageColor(_atlasSize, _atlasSize, BLANK);
		_atlases.push_back(LoadTextureFromImage(blank));
		UnloadImage(blank);
	}
	const raylib::Rectangle source = atlasSource(chunk.slot);
	UpdateTextureRec(_atlases[static_cast<std::size_t>(chunk.slot / perAtlas)],
					 raylib::Rectangle(std::floor(source.x), std::floor(source.y),
									   static_cast<float>(_size),
									   static_cast<float>(_size)),
					 chunk.pixels.data());
	return *this;
}

World::~World() noexcept {
	for (const Texture2D &atlas : _atlases)
		if (atlas.id != 0) UnloadTexture(atlas);
}

static raylib::Color edgeColor(Settings::Edge edge) {
	switch (edge) {
	case Settings::Edge::Wall:
		return raylib::Color(200, 200, 210, 255);
	case Settings::Edge::Void:
		return raylib::Color(220, 70, 70, 255);
	case Settings::Edge::Wrap:
		return raylib::Color(80, 150, 240, 255);
	}
	return WHITE;
}

static void drawEdges(const Settings::World &config, float line) {
	const float w = config.width;
	const float h = config.height;
	DrawLineEx(raylib::Vector2(0, 0), raylib::Vector2(w, 0), line,
			   edgeColor(config.getEdge(Settings::sideTop)));
	DrawLineEx(raylib::Vector2(0, h), raylib::Vector2(w, h), line,
			   edgeColor(config.getEdge(Settings::sideBottom)));
	DrawLineEx(raylib::Vector2(0, 0), raylib::Vector2(0, h), line,
			   edgeColor(config.getEdge(Settings::sideLeft)));
	DrawLineEx(raylib::Vector2(w, 0), raylib::Vector2(w, h), line,
			   edgeColor(config.getEdge(Settings::sideRight)));
}

World &World::draw(const Settings::Render &render, raylib::Rectangle view,
				   float zoom) {
	const float line = 1.5f / zoom;
	if (render.mode != _renderMode) {
		_renderMode = render.mode;
		redrawAll();
	}
	if (isFixed())
		DrawRectangleRec(raylib::Rectangle(0, 0, _config.width, _config.height),
						 worldColor);
	else if (render.worldBorder) {
		const raylib::Color axis(255, 255, 255, 40);
		DrawLineEx(raylib::Vector2(view.x, 0),
				   raylib::Vector2(view.x + view.width, 0), line, axis);
		DrawLineEx(raylib::Vector2(0, view.y),
				   raylib::Vector2(0, view.y + view.height), line, axis);
	}
	const float size = static_cast<float>(_size);
	std::vector<Chunk *> visible;
	std::vector<Chunk *> dirty;
	for (const auto &[id, chunk] : _chunks) {
		const raylib::Rectangle area(chunk->chunkX * size, chunk->chunkY * size,
									 size, size);
		if (!CheckCollisionRecs(area, view)) continue;
		if (render.chunkBorders)
			DrawRectangleLinesEx(area, 1.0f / zoom,
								 chunk->awake > 0
									 ? raylib::Color(80, 220, 120, 120)
									 : raylib::Color(255, 255, 255, 30));
		if (chunk->count == 0 && chunk->slot < 0) continue;
		visible.push_back(chunk.get());
		if (chunk->pixelsDirty || chunk->slot < 0) dirty.push_back(chunk.get());
	}
	{
		PROFILE_ZONE("colourPixels");
		const long jobs = static_cast<long>(dirty.size());
#pragma omp parallel for schedule(dynamic, 1) if (jobs > 1)
		for (long i = 0; i < jobs; ++i) colourPixels(*dirty[static_cast<std::size_t>(i)]);
	}
	for (Chunk *chunk : dirty) uploadPixels(*chunk);
	// Grouped by atlas: each atlas is one texture, so its chunks batch.
	std::sort(visible.begin(), visible.end(),
			  [](const Chunk *a, const Chunk *b) { return a->slot < b->slot; });
	const int perAtlas = (_atlasSize / _size) * (_atlasSize / _size);
	for (const Chunk *chunk : visible)
		DrawTexturePro(_atlases[static_cast<std::size_t>(chunk->slot / perAtlas)],
					   atlasSource(chunk->slot),
					   raylib::Rectangle(chunk->chunkX * size, chunk->chunkY * size,
										 size, size),
					   raylib::Vector2(0, 0), 0.0f, WHITE);
	if (render.reactionFlash)
		for (const Flash &spot : _flashes) {
			const raylib::Rectangle cell(static_cast<float>(spot.x),
										 static_cast<float>(spot.y), 1, 1);
			if (!CheckCollisionRecs(cell, view)) continue;
			const float alpha = std::clamp(spot.time / _flashSeconds, 0.0f, 1.0f);
			DrawRectangleRec(cell, raylib::Color(255, 255, 255,
												 static_cast<unsigned char>(
													 200.0f * alpha)));
		}
	if (isFixed() && render.worldBorder) drawEdges(_config, line);
	return *this;
}

const Particle *World::particleAt(std::int32_t x, std::int32_t y) const {
	if (isFixed() && !contains(raylib::Vector2(x + 0.5f, y + 0.5f)))
		return nullptr;
	const Chunk *chunk = findChunk(x >> _shift, y >> _shift);
	if (chunk == nullptr) return nullptr;
	const std::int32_t index = chunk->cells[local(x, y)];
	return index < 0 ? nullptr : &_particles[static_cast<std::size_t>(index)];
}

const MaterialRegistry &World::getMaterials() const noexcept {
	return _materials;
}

const Settings::World &World::getConfig() const noexcept {
	return _config;
}

bool World::isFixed() const noexcept {
	return _config.getMode() == Settings::WorldMode::Fixed;
}

bool World::contains(raylib::Vector2 position) const noexcept {
	if (!isFixed()) return true;
	return position.x >= 0.0f && position.y >= 0.0f &&
		   position.x < _config.width && position.y < _config.height;
}

raylib::Rectangle World::getStartArea() const noexcept {
	if (isFixed()) return raylib::Rectangle(0, 0, _config.width, _config.height);
	return raylib::Rectangle(-_infiniteStartWidth / 2, -_infiniteStartHeight / 2,
							 _infiniteStartWidth, _infiniteStartHeight);
}

std::size_t World::getParticleCount() const noexcept {
	return _particles.size();
}

std::size_t World::getCapacity() const noexcept {
	return _capacity;
}

std::size_t World::getChunkCount() const noexcept {
	return _chunks.size();
}

std::size_t World::getAwakeChunkCount() const noexcept {
	return _awakeChunks;
}

bool World::isChunkLimitHit() const noexcept {
	return _chunkLimitHit;
}

std::size_t World::getSteppedCount() const noexcept {
	return _stepped;
}

float World::getGround() const noexcept {
	return _ground;
}

std::string_view World::className() const noexcept {
	return "World";
}
