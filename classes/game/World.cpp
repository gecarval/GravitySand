#include "World.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

World::World(const Settings::World &config)
	: _config(config), _random(static_cast<std::uint64_t>(config.seed)) {
	spawnPreset();
}

World::~World() noexcept {
	_tree.clear();
}

World &World::spawnPreset() {
	const raylib::Rectangle area = getStartArea();
	const std::size_t count = static_cast<std::size_t>(_config.presetParticles);
	_particles.reserve(count);
	switch (_config.getPreset()) {
	case Settings::Preset::Empty:
		break;
	case Settings::Preset::FlatGround: {
		const float top = area.y + area.height * (1.0f - _groundDepth);
		const float bottom = area.y + area.height - PART_SIZE;
		for (std::size_t i = 0; i < count; ++i)
			spawn(raylib::Vector2(
				_random.range(area.x, area.x + area.width - PART_SIZE),
				_random.range(top, bottom)));
		break;
	}
	case Settings::Preset::Planet: {
		const raylib::Vector2 centre(area.x + area.width / 2,
									 area.y + area.height / 2);
		const float radius = std::min(area.width, area.height) * _planetRadius;
		for (std::size_t i = 0; i < count; ++i) {
			const float angle = _random.range(0.0f, 2.0f * std::numbers::pi_v<float>);
			const float distance = radius * std::sqrt(_random.unit());
			spawn(centre + raylib::Vector2(std::cos(angle), std::sin(angle)) *
							   distance);
		}
		break;
	}
	}
	return *this;
}

World &World::spawn(raylib::Vector2 position) {
	Particle &particle = _particles.emplace_back(
		static_cast<int>(_random.below(ParticleTypeLen)), position);
	particle.setPos(position);
	return *this;
}

World &World::step(float dt, const Settings::Gravity &gravity, bool wantTree) {
	if (wantTree || gravity.nbody) rebuildTree();
	if (gravity.nbody) {
		_gravity.setGravity(gravity.G);
		_gravity.attract(_tree);
	}
	applyGravity(gravity);
	for (Particle &particle : _particles) particle.update(dt);
	return isFixed() ? applyEdges() : despawnFar();
}

World &World::applyGravity(const Settings::Gravity &gravity) {
	if (!gravity.uniform) return *this;
	const float radians = gravity.uniformAngle * std::numbers::pi_v<float> / 180.0f;
	const raylib::Vector2 pull =
		raylib::Vector2(std::cos(radians), std::sin(radians)) *
		gravity.uniformStrength;
	for (Particle &particle : _particles)
		particle.setAcel(particle.getAcel() + pull);
	return *this;
}

World &World::rebuildTree() {
	_tree.clear();
	if (!_particles.empty()) _tree.build(_particles, treeBounds());
	return *this;
}

raylib::Rectangle World::treeBounds() const {
	if (isFixed()) return raylib::Rectangle(0, 0, _config.width, _config.height);
	raylib::Vector2 min = _particles.front().getPos();
	raylib::Vector2 max = min;
	for (const Particle &particle : _particles) {
		const raylib::Vector2 position = particle.getPos();
		min = raylib::Vector2(std::min(min.x, position.x), std::min(min.y, position.y));
		max = raylib::Vector2(std::max(max.x, position.x), std::max(max.y, position.y));
	}
	const float side = std::max(max.x - min.x, max.y - min.y) + 1.0f;
	return raylib::Rectangle(min.x, min.y, side, side);
}

World &World::removeAt(std::size_t index) {
	_particles[index] = _particles.back();
	_particles.pop_back();
	return *this;
}

static float wrap(float value, float length) {
	value = std::fmod(value, length);
	return value < 0.0f ? value + length : value;
}

// Returns false when the particle left through a Void edge.
bool World::keepInside(Particle &particle) const {
	raylib::Vector2 position = particle.getPos();
	raylib::Vector2 velocity = particle.getVel();
	const float		right = _config.width - PART_SIZE;
	const float		bottom = _config.height - PART_SIZE;
	struct Side {
		std::size_t side;
		float	   &coordinate;
		float	   &speed;
		bool		outside;
		float		limit;
		float		length;
	};
	const Side sides[] = {
		{Settings::sideLeft, position.x, velocity.x, position.x < 0.0f, 0.0f,
		 _config.width},
		{Settings::sideRight, position.x, velocity.x, position.x > right,
		 right, _config.width},
		{Settings::sideTop, position.y, velocity.y, position.y < 0.0f, 0.0f,
		 _config.height},
		{Settings::sideBottom, position.y, velocity.y, position.y > bottom,
		 bottom, _config.height},
	};
	for (const Side &side : sides) {
		if (!side.outside) continue;
		switch (_config.getEdge(side.side)) {
		case Settings::Edge::Wall:
			side.coordinate = side.limit;
			side.speed = 0.0f;
			break;
		case Settings::Edge::Void:
			return false;
		case Settings::Edge::Wrap:
			side.coordinate = wrap(side.coordinate, side.length);
			break;
		}
	}
	particle.setPos(position);
	particle.setVel(velocity);
	return true;
}

World &World::applyEdges() {
	for (std::size_t i = _particles.size(); i-- > 0;)
		if (!keepInside(_particles[i])) removeAt(i);
	return *this;
}

raylib::Vector2 World::centreOfMass() const {
	raylib::Vector2 sum = raylib::Vector2::Zero();
	double			mass = 0.0;
	for (const Particle &particle : _particles) {
		sum += particle.getPos() * static_cast<float>(particle.getMass());
		mass += particle.getMass();
	}
	return mass > 0.0 ? sum / static_cast<float>(mass) : sum;
}

World &World::despawnFar() {
	if (_particles.empty()) return *this;
	const raylib::Vector2 centre = centreOfMass();
	const float limit = _config.despawnDistance * _config.despawnDistance;
	for (std::size_t i = _particles.size(); i-- > 0;)
		if (_particles[i].getPos().DistanceSqr(centre) > limit) removeAt(i);
	return *this;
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

const World &World::draw(const Settings::Render &render,
						 raylib::Rectangle view, float zoom) const {
	const float line = 1.5f / zoom;
	if (isFixed() && render.worldBorder) {
		const float w = _config.width;
		const float h = _config.height;
		DrawLineEx(raylib::Vector2(0, 0), raylib::Vector2(w, 0), line,
				   edgeColor(_config.getEdge(Settings::sideTop)));
		DrawLineEx(raylib::Vector2(0, h), raylib::Vector2(w, h), line,
				   edgeColor(_config.getEdge(Settings::sideBottom)));
		DrawLineEx(raylib::Vector2(0, 0), raylib::Vector2(0, h), line,
				   edgeColor(_config.getEdge(Settings::sideLeft)));
		DrawLineEx(raylib::Vector2(w, 0), raylib::Vector2(w, h), line,
				   edgeColor(_config.getEdge(Settings::sideRight)));
	} else if (!isFixed() && render.worldBorder) {
		const raylib::Color axis(255, 255, 255, 40);
		DrawLineEx(raylib::Vector2(view.x, 0),
				   raylib::Vector2(view.x + view.width, 0), line, axis);
		DrawLineEx(raylib::Vector2(0, view.y),
				   raylib::Vector2(0, view.y + view.height), line, axis);
	}
	for (const Particle &particle : _particles)
		if (CheckCollisionPointRec(particle.getPos(), view)) particle.render();
	if (render.quadTree) _tree.renderQuads(1.0f / zoom);
	return *this;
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

std::string_view World::className() const noexcept {
	return "World";
}
