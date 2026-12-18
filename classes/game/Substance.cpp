#include "Substance.hpp"

#include "World.hpp"

#include <algorithm>

Substance::Substance(const Properties &properties) : _properties(properties) {
}

const Substance::Properties &Substance::getProperties() const noexcept {
	return _properties;
}

const std::string &Substance::getName() const noexcept {
	return _properties.name;
}

Substance::Kind Substance::getKind() const noexcept {
	return _properties.kind;
}

bool Substance::hasLifetime() const noexcept {
	return _properties.lifeMax > 0.0f;
}

float Substance::spawnLife(Random &random) const noexcept {
	if (!hasLifetime()) return -1.0f;
	return random.range(_properties.lifeMin, _properties.lifeMax);
}

static unsigned char scaled(unsigned char channel, float factor) {
	return static_cast<unsigned char>(
		std::clamp(static_cast<float>(channel) * factor, 0.0f, 255.0f));
}

static raylib::Color shaded(raylib::Color color, std::uint8_t shade,
							float amount) {
	const float factor =
		1.0f + (static_cast<float>(shade) / 127.5f - 1.0f) * amount;
	return raylib::Color(scaled(color.r, factor), scaled(color.g, factor),
						 scaled(color.b, factor), color.a);
}

raylib::Color Substance::colorOf(const Particle &particle) const {
	return shaded(_properties.color, particle.shade, _properties.shade);
}

// Tries both diagonals below, in random order.
bool Substance::slideDiagonally(World &world, std::size_t index,
							   const StepContext &context, int down) const {
	(void)context;
	const int first = world.random().chance(0.5f) ? down + 1 : down - 1;
	const int second = 2 * down - first;
	for (int direction : {first, second}) {
		const Direction step = directionAt(direction);
		const World::Move move = world.tryMove(index, step.x, step.y);
		if (move != World::Move::Blocked) return true;
	}
	return false;
}

// Moves up to `distance` cells sideways, trying the other side if the first
// is blocked straight away.
bool Substance::spread(World &world, std::size_t index,
					  const StepContext &context, int down,
					  int distance) const {
	(void)context;
	const int first = world.random().chance(0.5f) ? down + 2 : down - 2;
	const int second = 2 * down - first;
	for (int direction : {first, second}) {
		const Direction step = directionAt(direction);
		int				moved = 0;
		for (; moved < distance; ++moved) {
			const World::Move move = world.tryMove(index, step.x, step.y);
			if (move == World::Move::Removed) return true;
			if (move == World::Move::Blocked) break;
		}
		if (moved > 0) return true;
	}
	return false;
}

bool Substance::driftSideways(World &world, std::size_t index,
							 const StepContext &context, int down) const {
	(void)context;
	if (!world.random().chance(_properties.drift)) return false;
	const int		direction = world.random().chance(0.5f) ? down + 2 : down - 2;
	const Direction step = directionAt(direction);
	return world.tryMove(index, step.x, step.y) != World::Move::Blocked;
}

std::string_view Substance::className() const noexcept {
	return "Substance";
}

Solid::Solid(const Properties &properties)
	: Substance(properties) {
}

void Solid::step(World &world, std::size_t index,
						 const StepContext &context) const {
	if (_properties.rigid) return;
	if (!world.travel(index, context, _properties)) return;
	if (!context.hasDown) return;
	const int down = _properties.gravityScale < 0.0f ? context.down + 4
													 : context.down;
	Particle &particle = world.particle(index);
	if (!world.isBlocked(particle, down)) {
		driftSideways(world, index, context, down);
		return;
	}
	particle.velocityX *= 1.0f - _properties.friction;
	particle.velocityY *= 1.0f - _properties.friction;
	if (world.random().chance(1.0f - _properties.friction))
		slideDiagonally(world, index, context, down);
}

std::string_view Solid::className() const noexcept {
	return "Solid";
}

Liquid::Liquid(const Properties &properties)
	: Substance(properties) {
}

void Liquid::step(World &world, std::size_t index,
						  const StepContext &context) const {
	if (!world.travel(index, context, _properties)) return;
	if (!context.hasDown) return;
	const int down = _properties.gravityScale < 0.0f ? context.down + 4
													 : context.down;
	if (!world.isBlocked(world.particle(index), down)) return;
	if (slideDiagonally(world, index, context, down)) return;
	if (world.random().chance(1.0f - _properties.friction))
		spread(world, index, context, down, _properties.fluidity);
}

std::string_view Liquid::className() const noexcept {
	return "Liquid";
}

Gas::Gas(const Properties &properties) : Substance(properties) {
}

// Gases fall "up": their gravity scale is negative, so the rules run against
// the opposite direction.
void Gas::step(World &world, std::size_t index,
					   const StepContext &context) const {
	if (hasLifetime()) {
		Particle &particle = world.particle(index);
		particle.life -= context.dt;
		if (particle.life <= 0.0f) {
			world.remove(index);
			return;
		}
	}
	if (!world.travel(index, context, _properties)) return;
	if (!context.hasDown) return;
	const int down = _properties.gravityScale < 0.0f ? context.down + 4
													 : context.down;
	if (driftSideways(world, index, context, down)) return;
	if (!world.isBlocked(world.particle(index), down)) return;
	if (slideDiagonally(world, index, context, down)) return;
	spread(world, index, context, down, _properties.fluidity);
}

raylib::Color Gas::colorOf(const Particle &particle) const {
	if (!hasLifetime()) return Substance::colorOf(particle);
	const float t =
		1.0f - std::clamp(particle.life / _properties.lifeMax, 0.0f, 1.0f);
	const raylib::Color from = _properties.color;
	const raylib::Color to = _properties.colorEnd;
	const auto mix = [t](unsigned char a, unsigned char b) {
		return static_cast<unsigned char>(a + (b - a) * t);
	};
	const raylib::Color blended(mix(from.r, to.r), mix(from.g, to.g),
								mix(from.b, to.b), mix(from.a, to.a));
	return shaded(blended, particle.shade, _properties.shade);
}

std::string_view Gas::className() const noexcept {
	return "Gas";
}
