// Heat diffusion and reactions (M3). Part of World, kept in its own file.
#include "World.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

// The four side neighbours. Heat flows only through sides, which keeps the
// explicit step stable with a simple bound (4 pairs per cell).
constexpr Direction sides[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};

float harmonic(float a, float b) noexcept {
	return a + b > 0.0f ? 2.0f * a * b / (a + b) : 0.0f;
}

bool isAir(World::Cell cell) noexcept {
	return cell == World::Cell::Free || cell == World::Cell::Void;
}

} // namespace

float World::heightOf(const Particle	&particle,
					  const StepContext &context) const noexcept {
	return (particle.x + particle.offsetX) * context.upX +
		   (particle.y + particle.offsetY) * context.upY - context.ground;
}

// Air gets colder with height above the ground, so high clouds can snow.
float World::ambientAt(const Particle &particle, const StepContext &context,
					   const Settings::Thermal &thermal) const noexcept {
	if (!context.hasDown || thermal.lapseRate <= 0.0f) return thermal.ambient;
	const float height = std::max(0.0f, heightOf(particle, context));
	return std::max(absoluteZero, thermal.ambient - thermal.lapseRate * height);
}

std::int32_t World::indexAt(const Target &target) const {
	if (target.cell != Cell::Occupied) return -1;
	return findChunk(target.x >> _shift, target.y >> _shift)
		->cells[local(target.x, target.y)];
}

// Explicit diffusion: each side pair exchanges heat in proportion to the
// temperature difference and the harmonic mean of the two conductivities,
// divided by each side's heat capacity, so energy is conserved between
// particles. Free cells are air at the ambient temperature (a heat sink);
// walls insulate. Heat sources (fire) hold their spawn temperature. The step
// is split into substeps so no pair moves more than a quarter of the
// difference per substep.
World &World::diffuseHeat(const StepContext		&context,
						  const Settings::Thermal &thermal) {
	_clamped = 0;
	const std::size_t count = _particles.size();
	if (!thermal.enabled || count == 0 || thermal.rate <= 0.0f) return *this;

	const std::size_t  kinds = _materials.size();
	std::vector<float> conductivity(kinds);
	std::vector<float> capacity(kinds);
	std::vector<float> source(kinds, std::numeric_limits<float>::quiet_NaN());
	float			   highest = thermal.airConductivity;
	float			   smallest = std::numeric_limits<float>::max();
	for (std::size_t m = 0; m < kinds; ++m) {
		const Substance::Properties &p = _materials.at(m).getProperties();
		conductivity[m] = p.conductivity;
		capacity[m] = std::max(p.heatCapacity, 0.05f);
		if (p.heatSource) source[m] = p.temperature;
		highest = std::max(highest, p.conductivity);
		smallest = std::min(smallest, capacity[m]);
	}
	const float worst = thermal.rate * highest * context.dt / smallest;
	const int	substeps = std::clamp(
		  static_cast<int>(std::ceil(worst / _maxPairCoefficient)), 1,
		  _maxHeatSubsteps);
	const float h = context.dt / static_cast<float>(substeps);
	const float rate =
		std::min(thermal.rate, _maxPairCoefficient * smallest / (highest * h));
	const bool showHeat = static_cast<Settings::RenderMode>(_renderMode) ==
						  Settings::RenderMode::Temperature;

	const bool				   fixed = isFixed();
	const std::int32_t		   width = static_cast<std::int32_t>(_config.width);
	const std::int32_t		   height = static_cast<std::int32_t>(_config.height);
	const std::vector<Chunk *> chunks = heatChunks();
	std::vector<float>		   change(chunks.size(), 0.0f);
	for (int substep = 0; substep < substeps; ++substep) {
		_heatDelta.assign(count, 0.0f);
		for (Chunk *chunk : chunks) {
			const std::int32_t originX = chunk->chunkX << _shift;
			const std::int32_t originY = chunk->chunkY << _shift;
			for (const std::int32_t cell : chunk->cells) {
				if (cell < 0) continue;
				const std::size_t i = static_cast<std::size_t>(cell);
				Particle		 &particle = _particles[i];
				const float		  ki = conductivity[particle.material];
				if (!std::isnan(source[particle.material]))
					particle.temperature = source[particle.material];
				// A broken temperature is reset before it can spread.
				if (!std::isfinite(particle.temperature)) {
					particle.temperature = thermal.ambient;
					++_clamped;
				}
				if (ki <= 0.0f) continue;
				const float ci = capacity[particle.material];
				float		ambient = std::numeric_limits<float>::quiet_NaN();
				for (std::size_t s = 0; s < std::size(sides); ++s) {
					const std::int32_t nx = particle.x + sides[s].x;
					const std::int32_t ny = particle.y + sides[s].y;
					const std::int32_t lx = nx - originX;
					const std::int32_t ly = ny - originY;
					std::int32_t	   other = -1;
					bool			   air = false;
					// Fast path inside the chunk (and the world); the edges
					// of a chunk go through the edge rules.
					if (lx >= 0 && lx < _size && ly >= 0 && ly < _size &&
						(!fixed || (nx >= 0 && ny >= 0 && nx < width &&
									ny < height))) {
						other = chunk->cells[(static_cast<std::size_t>(ly)
											  << _shift) |
											 static_cast<std::size_t>(lx)];
						air = other < 0;
					} else {
						const Target target = resolve(nx, ny);
						air = isAir(target.cell);
						if (target.cell == Cell::Occupied && s < 2) {
							const Chunk *near =
								findChunk(target.x >> _shift, target.y >> _shift);
							if (near->heatMark)
								other = near->cells[local(target.x, target.y)];
						}
					}
					if (air) {
						if (thermal.airConductivity <= 0.0f) continue;
						if (std::isnan(ambient))
							ambient = ambientAt(particle, context, thermal);
						const float g =
							rate * h * harmonic(ki, thermal.airConductivity);
						_heatDelta[i] +=
							g * (ambient - particle.temperature) / ci;
						continue;
					}
					// Each pair once: only through the right and bottom
					// sides, and only with particles that get updated too.
					if (s >= 2 || other < 0) continue;
					const std::size_t j = static_cast<std::size_t>(other);
					const Particle &neighbour = _particles[j];
					const float		kj = conductivity[neighbour.material];
					const float		flow =
						rate * h * harmonic(ki, kj) *
						(neighbour.temperature - particle.temperature);
					_heatDelta[i] += flow / ci;
					_heatDelta[j] -= flow / capacity[neighbour.material];
				}
			}
		}
		for (std::size_t c = 0; c < chunks.size(); ++c) {
			Chunk *chunk = chunks[c];
			for (const std::int32_t cell : chunk->cells) {
				if (cell < 0) continue;
				Particle &particle = _particles[static_cast<std::size_t>(cell)];
				if (!std::isnan(source[particle.material])) continue;
				const float before = particle.temperature;
				float		after = before + _heatDelta[static_cast<std::size_t>(cell)];
				if (!std::isfinite(after)) {
					after = thermal.ambient;
					++_clamped;
				} else if (after < absoluteZero || after > maxTemperature) {
					after = std::clamp(after, absoluteZero, maxTemperature);
					++_clamped;
				}
				particle.temperature = after;
				change[c] = std::max(change[c], std::abs(after - before));
			}
		}
	}
	// A chunk whose temperatures stopped changing cools off and is skipped
	// until something moves, reacts or is heated near it.
	for (std::size_t c = 0; c < chunks.size(); ++c) {
		Chunk *chunk = chunks[c];
		chunk->heatMark = false;
		if (change[c] > _heatQuiet) {
			chunk->heat = _heatTicks;
			if (showHeat) chunk->pixelsDirty = true;
		} else if (chunk->heat > 0) {
			--chunk->heat;
		}
	}
	return *this;
}

// Chunks that are awake or still changing temperature, plus their
// neighbours so heat crosses chunk borders. Fixed worlds with a wrap edge
// take every chunk, because wrapped neighbours aren't adjacent chunks.
std::vector<Chunk *> World::heatChunks() {
	std::vector<Chunk *> chunks;
	const auto			 mark = [&chunks](Chunk *chunk) {
		if (chunk == nullptr || chunk->heatMark || chunk->count == 0) return;
		chunk->heatMark = true;
		chunks.push_back(chunk);
	};
	bool wraps = false;
	if (isFixed())
		for (std::size_t side = 0; side < 4; ++side)
			wraps = wraps || _config.getEdge(side) == Settings::Edge::Wrap;
	for (const auto &[id, chunk] : _chunks) {
		if (wraps) {
			mark(chunk.get());
			continue;
		}
		if (chunk->count == 0 || (chunk->heat <= 0 && chunk->awake <= 0))
			continue;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
				mark(findChunk(chunk->chunkX + dx, chunk->chunkY + dy));
	}
	return chunks;
}

int World::countAround(const Particle &particle, std::size_t a,
					   std::size_t b) const {
	int found = 0;
	for (const Direction &step : directions) {
		const std::int32_t other =
			indexAt(resolve(particle.x + step.x, particle.y + step.y));
		if (other < 0) continue;
		const std::size_t material =
			_particles[static_cast<std::size_t>(other)].material;
		if (material == a || material == b) ++found;
	}
	return found;
}

// A side neighbour of the given material that hasn't reacted this tick.
std::size_t World::findPartner(const Particle &particle, std::size_t material,
							   std::size_t start) const {
	for (const Direction &step : sides) {
		const std::int32_t other =
			indexAt(resolve(particle.x + step.x, particle.y + step.y));
		if (other < 0) continue;
		const std::size_t j = static_cast<std::size_t>(other);
		if (_particles[j].material != material) continue;
		if (j >= start || _converted[j] != 0) continue;
		return j;
	}
	return MaterialRegistry::npos;
}

World &World::flash(std::int32_t x, std::int32_t y) {
	if (_flashes.size() < _maxFlashes)
		_flashes.push_back(Flash{x, y, _flashSeconds});
	return *this;
}

// Keeps the index, cell, offset, velocity and temperature; only the material
// (and with it the mass, colour and rules) changes.
World &World::convert(std::size_t index, std::size_t material, float heat) {
	Particle &particle = _particles[index];
	particle.material = static_cast<std::uint16_t>(material);
	particle.life = _materials.at(material).spawnLife(_random);
	particle.temperature =
		std::clamp(particle.temperature + heat, absoluteZero, maxTemperature);
	particle.still = 0;
	Chunk *chunk = findChunk(particle.x >> _shift, particle.y >> _shift);
	chunk->changed = true;
	chunk->active = true;
	chunk->pixelsDirty = true;
	chunk->heat = _heatTicks;
	if (index < _converted.size()) _converted[index] = 1;
	wakeAround(particle.x, particle.y);
	return flash(particle.x, particle.y);
}

// remove() moves the last particle into the hole; carry its "reacted" mark
// along so a particle never reacts twice in one tick.
World &World::removeDuringReactions(std::size_t index, std::size_t start) {
	const std::size_t last = _particles.size() - 1;
	remove(index);
	if (index < start && index != last)
		_converted[index] = last < start ? _converted[last] : 1;
	return *this;
}

bool World::tryReaction(std::size_t index, const ReactionTable::Reaction &rule,
						const StepContext		&context,
						const Settings::Thermal &thermal, std::size_t start) {
	using Kind = ReactionTable::Kind;
	const Particle &particle = _particles[index];
	if (rule.hasThreshold &&
		!(rule.above ? particle.temperature > rule.threshold
					 : particle.temperature < rule.threshold))
		return false;
	if (rule.minHeight >= 0.0f && context.hasDown &&
		heightOf(particle, context) < rule.minHeight)
		return false;
	if (rule.neighbours > 0 &&
		countAround(particle, rule.from, rule.to) < rule.neighbours)
		return false;
	std::size_t partner = MaterialRegistry::npos;
	if (rule.kind == Kind::Contact) {
		partner = findPartner(particle, rule.other, start);
		if (partner == MaterialRegistry::npos) return false;
	}
	Target target{Cell::Blocked, 0, 0};
	if (rule.kind == Kind::Emit) {
		const int		down = context.hasDown
								   ? context.down
								   : static_cast<int>(_random.below(8));
		const Direction step = directionAt(down);
		target = resolve(particle.x + step.x, particle.y + step.y);
		// Never overwrite: an occupied cell keeps the moisture for later.
		if (target.cell != Cell::Free) return false;
	}
	if (rule.chance < 1.0f && !_random.chance(rule.chance)) return false;

	switch (rule.kind) {
	case Kind::Threshold:
		convert(index, rule.to, thermal.latentHeat ? rule.heat : 0.0f);
		return true;
	case Kind::Contact:
		convert(index, rule.to, rule.heat);
		convert(partner, rule.otherTo, rule.otherHeat);
		return true;
	case Kind::Emit: {
		const float temperature = particle.temperature;
		if (spawn(rule.to, target.x, target.y, false) != Spawn::Spawned)
			return false;
		_particles.back().temperature = temperature;
		flash(target.x, target.y);
		removeDuringReactions(index, start);
		return true;
	}
	}
	return false;
}

// One pass over the pool, from the end, so removals (emits) only move
// particles that were already visited. A particle converts at most once per
// tick, so Stone -> Lava -> Stone can't chain within a tick.
World &World::react(const StepContext &context, const Settings::Thermal &thermal) {
	for (Flash &spot : _flashes) spot.time -= context.dt;
	std::erase_if(_flashes, [](const Flash &spot) { return spot.time <= 0.0f; });
	const std::size_t rules = _reactions != nullptr ? _reactions->size() : 0;
	if (_reactionCounts.size() != rules) {
		_reactionCounts.assign(rules, 0);
		_reactionRates.assign(rules, 0);
	}
	_rateTimer += context.dt;
	if (_rateTimer >= 1.0f) {
		_reactionRates = _reactionCounts;
		std::fill(_reactionCounts.begin(), _reactionCounts.end(), 0);
		_rateTimer = _rateTimer >= 2.0f ? 0.0f : _rateTimer - 1.0f;
	}
	if (_reactions == nullptr || !thermal.reactions) return *this;

	const std::size_t start = _particles.size();
	_converted.assign(start, 0);
	for (std::size_t i = start; i-- > 0;) {
		if (i >= _particles.size() || _converted[i] != 0) continue;
		for (std::size_t r : _reactions->rulesFor(_particles[i].material)) {
			const ReactionTable::Reaction &rule = _reactions->at(r);
			if (!rule.enabled) continue;
			if (tryReaction(i, rule, context, thermal, start)) {
				++_reactionCounts[r];
				break;
			}
		}
	}
	return *this;
}

bool World::addHeat(std::int32_t x, std::int32_t y, float celsius) {
	if (isFixed() && !contains(raylib::Vector2(x + 0.5f, y + 0.5f)))
		return false;
	Chunk *chunk = findChunk(x >> _shift, y >> _shift);
	if (chunk == nullptr) return false;
	const std::int32_t index = chunk->cells[local(x, y)];
	if (index < 0) return false;
	Particle &particle = _particles[static_cast<std::size_t>(index)];
	particle.temperature = std::clamp(particle.temperature + celsius,
									  absoluteZero, maxTemperature);
	chunk->pixelsDirty = true;
	chunk->heat = _heatTicks;
	return true;
}

const ReactionTable *World::getReactions() const noexcept {
	return _reactions;
}

const std::vector<std::size_t> &World::getReactionRates() const noexcept {
	return _reactionRates;
}

std::size_t World::getClampedCount() const noexcept {
	return _clamped;
}

// Water in all its forms; boiling, clouds and rain should keep it constant.
std::size_t World::countWater() const noexcept {
	std::size_t total = 0;
	for (const Particle &particle : _particles)
		if (particle.material < _isWater.size() && _isWater[particle.material])
			++total;
	return total;
}
