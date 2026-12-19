#include "GravityField.hpp"
#include "Profiler.hpp"

#include <algorithm>
#include <cmath>

GravityField::GravityField(float leafSize)
	: _originX(0.0), _originY(0.0), _minHalf(leafSize * 0.5f) {
}

std::int32_t GravityField::makeNode(float centreX, float centreY, float half,
									int depth) {
	_nodes.push_back(Node{centreX, centreY, half, 0.0f, 0.0f, 0.0f,
						  {-1, -1, -1, -1}, depth});
	return static_cast<std::int32_t>(_nodes.size() - 1);
}

// Walks down from the root, adding the mass to every node on the way. A
// leaf holding one mass splits when a second one arrives, until the leaf is
// one block wide; masses that land in the same smallest leaf are merged.
void GravityField::insert(float x, float y, float mass) {
	std::int32_t node = 0;
	while (true) {
		Node	   &current = _nodes[static_cast<std::size_t>(node)];
		const bool	leaf = current.child[0] < 0 && current.child[1] < 0 &&
						  current.child[2] < 0 && current.child[3] < 0;
		const bool	empty = current.mass <= 0.0f;
		if (leaf && (empty || current.half <= _minHalf)) {
			current.mass += mass;
			current.massX += mass * x;
			current.massY += mass * y;
			return;
		}
		if (leaf) {
			// Push the mass already here one level down first.
			const float oldMass = current.mass;
			const float oldX = current.massX / oldMass;
			const float oldY = current.massY / oldMass;
			const int	quadrant = (oldX >= current.centreX ? 1 : 0) |
								 (oldY >= current.centreY ? 2 : 0);
			const float half = current.half * 0.5f;
			const float cx =
				current.centreX + ((quadrant & 1) ? half : -half);
			const float cy =
				current.centreY + ((quadrant & 2) ? half : -half);
			const int		   depth = current.depth + 1;
			const std::int32_t child = makeNode(cx, cy, half, depth);
			Node &moved = _nodes[static_cast<std::size_t>(child)];
			moved.mass = oldMass;
			moved.massX = oldMass * oldX;
			moved.massY = oldMass * oldY;
			_nodes[static_cast<std::size_t>(node)].child[quadrant] = child;
		}
		Node &parent = _nodes[static_cast<std::size_t>(node)];
		parent.mass += mass;
		parent.massX += mass * x;
		parent.massY += mass * y;
		const int quadrant =
			(x >= parent.centreX ? 1 : 0) | (y >= parent.centreY ? 2 : 0);
		if (parent.child[quadrant] < 0) {
			const float half = parent.half * 0.5f;
			const float cx = parent.centreX + ((quadrant & 1) ? half : -half);
			const float cy = parent.centreY + ((quadrant & 2) ? half : -half);
			const int	depth = parent.depth + 1;
			const std::int32_t child = makeNode(cx, cy, half, depth);
			_nodes[static_cast<std::size_t>(node)].child[quadrant] = child;
			Node &created = _nodes[static_cast<std::size_t>(child)];
			created.mass = mass;
			created.massX = mass * x;
			created.massY = mass * y;
			return;
		}
		node = parent.child[quadrant];
	}
}

// The root is a square whose side is a power of two around the masses, so
// the tree keeps the same shape from frame to frame while nothing grows.
GravityField &GravityField::build(const std::vector<Mass> &masses,
								  const std::vector<Mass> &attractors,
								  const Params			  &params) {
	PROFILE_ZONE("GravityField::build");
	_params = params;
	_attractors = attractors;
	_nodes.clear();
	if (masses.empty()) {
		_originX = 0.0;
		_originY = 0.0;
		return *this;
	}
	double minX = masses.front().x, maxX = minX;
	double minY = masses.front().y, maxY = minY;
	for (const Mass &m : masses) {
		minX = std::min(minX, m.x);
		maxX = std::max(maxX, m.x);
		minY = std::min(minY, m.y);
		maxY = std::max(maxY, m.y);
	}
	const double extent = std::max(maxX - minX, maxY - minY) + 2.0 * _minHalf;
	double		 half = _minHalf;
	while (half * 2.0 < extent) half *= 2.0;
	const double step = 2.0 * _minHalf;
	_originX = std::floor((minX + maxX) * 0.5 / step) * step;
	_originY = std::floor((minY + maxY) * 0.5 / step) * step;
	half *= 2.0; // room for the snapped centre
	_nodes.reserve(masses.size() * 2);
	makeNode(0.0f, 0.0f, static_cast<float>(half), 0);
	for (const Mass &m : masses)
		if (m.mass > 0.0f)
			insert(static_cast<float>(m.x - _originX),
				   static_cast<float>(m.y - _originY), m.mass);
	for (Node &node : _nodes)
		if (node.mass > 0.0f) {
			node.massX /= node.mass;
			node.massY /= node.mass;
		}
	return *this;
}

// θ-criterion walk with an explicit stack: a node far enough away (its size
// over the distance under θ, plus the offset of its centre of mass) counts
// as one mass at its centre of mass.
// Softening ε keeps the pull finite next to a mass. Returns the acceleration
// and the potential φ (negative, rising toward zero far away).
GravityField::Sample GravityField::at(double x, double y) const noexcept {
	Sample		sample;
	const float g = _params.g;
	const float soft2 = _params.softening * _params.softening;
	const auto	add = [&sample, g, soft2](float dx, float dy, float mass) {
		 const float inverse = 1.0f / std::sqrt(dx * dx + dy * dy + soft2);
		 const float pull = g * mass * inverse * inverse * inverse;
		 sample.x += pull * dx;
		 sample.y += pull * dy;
		 sample.potential -= g * mass * inverse;
	};
	for (const Mass &attractor : _attractors)
		add(static_cast<float>(attractor.x - x),
			static_cast<float>(attractor.y - y), attractor.mass);
	if (_nodes.empty()) return sample;
	const float	 px = static_cast<float>(x - _originX);
	const float	 py = static_cast<float>(y - _originY);
	const float	 inverseTheta = 1.0f / std::max(_params.theta, 1e-3f);
	std::int32_t stack[256];
	int			 top = 0;
	stack[top++] = 0;
	while (top > 0) {
		const Node &node = _nodes[static_cast<std::size_t>(stack[--top])];
		if (node.mass <= 0.0f) continue;
		const float dx = node.massX - px;
		const float dy = node.massY - py;
		const float distance2 = dx * dx + dy * dy;
		const bool	leaf = node.child[0] < 0 && node.child[1] < 0 &&
						  node.child[2] < 0 && node.child[3] < 0;
		// Barnes' offset criterion: a node whose centre of mass sits off its
		// middle must be further away to count as one mass.
		const float reach =
			2.0f * node.half * inverseTheta +
			std::sqrt((node.massX - node.centreX) * (node.massX - node.centreX) +
					  (node.massY - node.centreY) * (node.massY - node.centreY));
		if (leaf || distance2 > reach * reach) {
			add(dx, dy, node.mass);
			continue;
		}
		for (std::int32_t child : node.child)
			if (child >= 0 && top < 256) stack[top++] = child;
	}
	return sample;
}

// The exact sum, for tests and the accuracy check.
GravityField::Sample
GravityField::direct(double x, double y,
					 const std::vector<Mass> &masses) const noexcept {
	Sample		sample;
	const float g = _params.g;
	const float soft2 = _params.softening * _params.softening;
	for (const Mass &m : masses) {
		const float dx = static_cast<float>(m.x - x);
		const float dy = static_cast<float>(m.y - y);
		const float inverse = 1.0f / std::sqrt(dx * dx + dy * dy + soft2);
		const float pull = g * m.mass * inverse * inverse * inverse;
		sample.x += pull * dx;
		sample.y += pull * dy;
		sample.potential -= g * m.mass * inverse;
	}
	return sample;
}

const std::vector<GravityField::Node> &GravityField::getNodes() const noexcept {
	return _nodes;
}

const std::vector<GravityField::Mass> &
GravityField::getAttractors() const noexcept {
	return _attractors;
}

const GravityField::Params &GravityField::getParams() const noexcept {
	return _params;
}

double GravityField::getOriginX() const noexcept {
	return _originX;
}

double GravityField::getOriginY() const noexcept {
	return _originY;
}

bool GravityField::empty() const noexcept {
	return _nodes.empty() && _attractors.empty();
}

std::string_view GravityField::className() const noexcept {
	return "GravityField";
}
