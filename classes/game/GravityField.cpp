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

// Builds the node for a square and the masses in it, top-down: a square
// with one mass, or one block wide, is a leaf holding them all; otherwise
// the masses are split into quadrants (x >= centre is the right half, as
// the walk reads it) and each non-empty quadrant gets its own node. The
// shape is the one inserting the masses one by one gave, without chasing
// down from the root for every mass. Node sums are weighted until build()
// divides them.
std::int32_t GravityField::buildRange(float centreX, float centreY, float half,
									  int depth, Item *begin, Item *end) {
	const std::int32_t node = makeNode(centreX, centreY, half, depth);
	if (end - begin == 1 || half <= _minHalf) {
		float mass = 0.0f, x = 0.0f, y = 0.0f;
		for (const Item *item = begin; item != end; ++item) {
			mass += item->mass;
			x += item->mass * item->x;
			y += item->mass * item->y;
		}
		Node &leaf = _nodes[static_cast<std::size_t>(node)];
		leaf.mass = mass;
		leaf.massX = x;
		leaf.massY = y;
		return node;
	}
	Item *const bottom = std::partition(
		begin, end, [centreY](const Item &item) { return item.y < centreY; });
	Item *const split[5] = {
		begin,
		std::partition(begin, bottom,
					   [centreX](const Item &item) { return item.x < centreX; }),
		bottom,
		std::partition(bottom, end,
					   [centreX](const Item &item) { return item.x < centreX; }),
		end};
	const float child = half * 0.5f;
	float		mass = 0.0f, x = 0.0f, y = 0.0f;
	for (int quadrant = 0; quadrant < 4; ++quadrant) {
		// Quadrant order: 0 left-top, 1 right-top, 2 left-bottom, 3
		// right-bottom (bit 0: x >= centre, bit 1: y >= centre).
		Item *const from = split[quadrant];
		Item *const to = split[quadrant + 1];
		if (from == to) continue;
		const std::int32_t made = buildRange(
			centreX + ((quadrant & 1) ? child : -child),
			centreY + ((quadrant & 2) ? child : -child), child, depth + 1, from, to);
		const Node &built = _nodes[static_cast<std::size_t>(made)];
		mass += built.mass;
		x += built.massX;
		y += built.massY;
		_nodes[static_cast<std::size_t>(node)].child[quadrant] = made;
	}
	Node &parent = _nodes[static_cast<std::size_t>(node)];
	parent.mass = mass;
	parent.massX = x;
	parent.massY = y;
	return node;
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
	_items.clear();
	for (const Mass &m : masses)
		if (m.mass > 0.0f)
			_items.push_back(Item{static_cast<float>(m.x - _originX),
								  static_cast<float>(m.y - _originY), m.mass});
	_nodes.reserve(_items.size() * 2 + 1);
	if (_items.empty())
		makeNode(0.0f, 0.0f, static_cast<float>(half), 0);
	else
		buildRange(0.0f, 0.0f, static_cast<float>(half), 0, _items.data(),
				   _items.data() + _items.size());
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
