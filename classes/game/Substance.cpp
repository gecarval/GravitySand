#include "Substance.hpp"

#include "World.hpp"

#include <algorithm>
#include <cmath>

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

Substance::Properties &Substance::editProperties() noexcept {
	return _properties;
}

int Substance::fallDirection(const StepContext &context) const noexcept {
	return _properties.gravityScale < 0.0f ? context.down + 4 : context.down;
}

bool Substance::fallWithGravity(World &world, std::size_t index,
								const StepContext &context) const {
	if (context.integrated) return world.travel(index, context, _properties, 0.0f, 0.0f);
	return world.travel(index, context, _properties,
						context.gravityX * _properties.gravityScale + context.forceX,
						context.gravityY * _properties.gravityScale + context.forceY);
}

static void damp(Particle &particle, float friction) {
	particle.velocityX *= 1.0f - friction;
	particle.velocityY *= 1.0f - friction;
}

Solid::Solid(const Properties &properties) : Substance(properties) {
}

// A resting grain only tries to slide with probability 1 - friction. A grain
// that fails falls asleep until something next to it changes, so high
// friction holds piles steeper than 45 degrees.
void Solid::step(World &world, std::size_t index,
				 const StepContext &context) const {
	if (_properties.rigid) return;
	if (!fallWithGravity(world, index, context)) return;
	if (!context.hasDown) return;
	const int down = fallDirection(context);
	Particle &particle = world.particle(index);
	if (!world.isBlocked(particle, down)) {
		driftSideways(world, index, context, down);
		return;
	}
	damp(particle, _properties.friction);
	if (world.random().chance(1.0f - _properties.friction))
		slideDiagonally(world, index, context, down);
}

std::string_view Solid::className() const noexcept {
	return "Solid";
}

Liquid::Liquid(const Properties &properties) : Substance(properties) {
}

// Surface particles only move sideways toward a drop they can see along
// their row (looking further than they can move in one tick); particles with
// something on top of them are pressed sideways into any free cell. A drop can
// open far along the row without waking anyone nearby, so surface particles
// with an open side stay awake; in a level pool only the few at the edge of a
// part-filled top row do.
bool Liquid::flowSideways(World &world, std::size_t index, int down) const {
	Particle		 &particle = world.particle(index);
	const Direction below = directionAt(down);
	const Direction above = directionAt(down + 4);
	const Particle *top =
		world.particleAt(particle.x + above.x, particle.y + above.y);
	const bool pressed =
		top != nullptr &&
		world.getMaterials().at(top->material).getKind() != Kind::Gas;
	const int first = particle.flow();
	for (int flow : {first, -first}) {
		const Direction side = directionAt(flow > 0 ? down - 2 : down + 2);
		int				run = 0;
		int				drop = 0;
		const int		reach = _properties.fluidity * _levelReach;
		for (int k = 1; k <= reach; ++k) {
			const std::int32_t x = particle.x + side.x * k;
			const std::int32_t y = particle.y + side.y * k;
			const World::Cell  cell = world.probeFar(x, y, particle.x, particle.y);
			if (cell != World::Cell::Free && cell != World::Cell::Void) break;
			run = k;
			const World::Cell under =
				world.probeFar(x + below.x, y + below.y, particle.x, particle.y);
			if (under == World::Cell::Free || under == World::Cell::Void) {
				drop = k;
				break;
			}
		}
		const int steps = std::min(drop > 0 ? drop : (pressed ? run : 0),
								   _properties.fluidity);
		if (steps == 0) continue;
		particle.setFlow(flow);
		for (int s = 0; s < steps; ++s) {
			const World::Move move = world.tryMove(index, side.x, side.y);
			if (move == World::Move::Removed) return true;
			if (move == World::Move::Blocked) break;
		}
		return true;
	}
	particle.setFlow(-first);
	if (pressed) return false;
	for (int side : {down - 2, down + 2}) {
		const Direction step = directionAt(side);
		const World::Cell cell =
			world.probe(particle.x + step.x, particle.y + step.y);
		if (cell == World::Cell::Free || cell == World::Cell::Void) {
			world.keepAwake(index);
			break;
		}
	}
	return false;
}

// The nearest of the eight directions to (x, y).
static int headingOf(float x, float y) {
	const float turns = std::atan2(y, x) / (2.0f * 3.14159265f);
	return static_cast<int>(std::lround(turns * 8.0f)) & 7;
}

// A liquid particle solved by the pressure pass moves by its velocity in
// any direction. Only a move into a cell that is taken falls back to a
// rule: the two cells 45 degrees off the way it was going.
bool Liquid::followVelocity(World &world, std::size_t index,
							const StepContext &context) const {
	const Particle &before = world.particle(index);
	const float		vx = before.velocityX;
	const float		vy = before.velocityY;
	Direction		blocked{0, 0};
	if (!world.travel(index, context, _properties, 0.0f, 0.0f, &blocked))
		return true;
	if (blocked.x == 0 && blocked.y == 0) return true;
	const int heading = headingOf(blocked.x != 0 ? vx : 0.0f,
								  blocked.y != 0 ? vy : 0.0f);
	slideDiagonally(world, index, context, heading);
	return true;
}

void Liquid::step(World &world, std::size_t index,
				  const StepContext &context) const {
	if (context.integrated) {
		followVelocity(world, index, context);
		return;
	}
	if (!fallWithGravity(world, index, context)) return;
	if (!context.hasDown) return;
	const int down = fallDirection(context);
	Particle &particle = world.particle(index);
	if (!world.isBlocked(particle, down)) return;
	damp(particle, _properties.friction);
	if (slideDiagonally(world, index, context, down)) return;
	if (world.random().chance(1.0f - _properties.friction))
		flowSideways(world, index, down);
}

std::string_view Liquid::className() const noexcept {
	return "Liquid";
}

Gas::Gas(const Properties &properties) : Substance(properties) {
}

// Where the air would be as dense as this gas: H * ln(rho0 / rho), or the
// height set in materials.json. Each particle aims at its own spot inside a
// band of the configured thickness, so gases form a layer instead of a sheet.
float Gas::bandHeight(const StepContext &context,
					  const Particle	&particle) const noexcept {
	const float centre =
		bandCentre(_properties, context.airDensity, context.scaleHeight);
	const float spread = static_cast<float>(particle.shade) / 255.0f - 0.5f;
	return std::max(0.0f, centre + spread * context.bandThickness);
}

float Gas::bandCentre(const Properties &properties, float airDensity,
					 float scaleHeight) noexcept {
	if (properties.height >= 0.0f) return properties.height;
	if (properties.density <= 0.0f) return scaleHeight * 10.0f;
	if (properties.density < airDensity)
		return scaleHeight * std::log(airDensity / properties.density);
	return 0.0f;
}

// Banded gases are pushed toward their height above the ground like a
// spring, capped at their buoyancy; gases without a band (fire) just rise.
void Gas::step(World &world, std::size_t index,
			   const StepContext &context) const {
	Particle &particle = world.particle(index);
	if (hasLifetime()) {
		particle.life -= context.dt;
		if (particle.life <= 0.0f) {
			world.remove(index);
			return;
		}
		particle.shade = static_cast<std::uint8_t>(world.random().below(256));
	}
	if (context.forces) {
		stepOnForces(world, index, context);
		return;
	}
	const bool banded =
		context.hasDown && context.atmosphere && _properties.band;
	float error = 0.0f;
	int	  heading = fallDirection(context);
	bool  alive = true;
	if (banded) {
		error = bandHeight(context, particle) - context.height;
		const float limit =
			context.gravity * std::max(std::abs(_properties.gravityScale), 0.05f);
		const float push = std::clamp(error * context.stiffness, -limit, limit);
		heading = error > 0.0f ? context.down + 4 : context.down;
		alive = world.travel(index, context, _properties,
							 context.upX * push + context.forceX,
							 context.upY * push + context.forceY);
	} else {
		alive = fallWithGravity(world, index, context);
	}
	if (!alive) return;
	if (!context.hasDown) {
		if (world.random().chance(_properties.drift)) {
			const Direction step =
				directionAt(static_cast<int>(world.random().below(8)));
			world.tryMove(index, step.x, step.y);
		}
		return;
	}
	if (driftSideways(world, index, context, context.down)) return;
	if (banded && std::abs(error) < 1.0f) return;
	if (!world.isBlocked(world.particle(index), heading)) return;
	if (slideDiagonally(world, index, context, heading)) return;
	spread(world, index, context, heading, _properties.fluidity);
}

// M12, Forces model: buoyancy, a thermal kick and the M10 force move the
// gas; the band spring and the random drift don't apply. Buoyancy along
// gravity is g (1 - rho_air(h) / rho), with rho taken from the band centre
// so `height` still places the band: the gas rises where the air is
// denser and sinks where it is thinner. The kick is a random acceleration
// growing with sqrt(T), so warmer gas spreads further around its band.
void Gas::stepOnForces(World &world, std::size_t index,
					   const StepContext &context) const {
	Particle &particle = world.particle(index);
	float	  ax = context.forceX;
	float	  ay = context.forceY;
	if (context.hasDown) {
		float pull = context.gravity * _properties.gravityScale;
		if (context.atmosphere) {
			const float centre = bandCentre(_properties, context.airDensity,
											context.scaleHeight);
			const float own = context.airDensity *
							  std::exp(-centre / std::max(context.scaleHeight, 1e-3f));
			const float air =
				context.airDensity *
				std::exp(-std::max(context.height, 0.0f) /
						 std::max(context.scaleHeight, 1e-3f));
			pull = context.gravity * (1.0f - air / std::max(own, 1e-9f));
			pull = std::clamp(pull, -_maxBuoyancy * context.gravity,
							  context.gravity);
		}
		ax -= context.upX * pull;
		ay -= context.upY * pull;
	}
	// Scaled by the local pull (relative to the default 50 cells/s2), so a
	// band is as thick under a weak planet's pull as under strong uniform
	// gravity; weightless gas keeps the full kick.
	const float scale =
		context.hasDown ? context.gravity / _kickGravity : 1.0f;
	const float kick = context.thermalKick * scale *
					   std::sqrt(std::max(particle.temperature + 273.15f, 0.0f));
	if (kick > 0.0f) {
		const float angle = world.random().range(0.0f, 6.2831853f);
		ax += kick * std::cos(angle);
		ay += kick * std::sin(angle);
	}
	// Mixing: now and then swap with a gas neighbour, as often as the two
	// materials' mix allows (equal densities never swap otherwise).
	if (world.random().chance(_mixChance)) {
		const Direction step = directionAt(static_cast<int>(world.random().below(8)));
		if (world.swapGas(index, step.x, step.y)) return;
	}
	if (!world.travel(index, context, _properties, ax, ay)) return;
	const Particle &now = world.particle(index);
	const float		speed2 = now.velocityX * now.velocityX + now.velocityY * now.velocityY;
	if (speed2 <= 0.0f) return;
	const int heading = headingOf(ax, ay);
	if (!world.isBlocked(now, heading)) return;
	if (slideDiagonally(world, index, context, heading)) return;
	spread(world, index, context, heading, _properties.fluidity);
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
