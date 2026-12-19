#ifndef GRAVITYFIELD_HPP
#define GRAVITYFIELD_HPP

#include "Object.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

// Barnes–Hut gravity over point masses, as a flat quadtree rebuilt every
// tick: nodes live in one vector with child indices, nothing is allocated per
// node. The world feeds it 4x4-cell blocks of mass rather than particles, so
// subdivision stops at the block size. Positions are stored relative to the
// tree's centre, which keeps float precision far from the origin.
class GravityField : public Object {
  public:
	struct Mass {
		double x;
		double y;
		float  mass;
	};

	struct Sample {
		float x = 0.0f;
		float y = 0.0f;
		float potential = 0.0f;
	};

	struct Node {
		float		 centreX;
		float		 centreY;
		float		 half;
		float		 mass;
		float		 massX;
		float		 massY;
		std::int32_t child[4];
		int			 depth;
	};

	struct Params {
		float g = 8.0f;
		float theta = 0.6f;
		float softening = 3.0f;
	};

  private:
	std::vector<Node> _nodes;
	std::vector<Mass> _attractors;
	double			  _originX;
	double			  _originY;
	float			  _minHalf;
	Params			  _params;

	std::int32_t makeNode(float centreX, float centreY, float half, int depth);
	void		 insert(float x, float y, float mass);

  public:
	explicit GravityField(float leafSize = 4.0f);
	GravityField(GravityField &&other) noexcept = default;
	GravityField(const GravityField &other) = default;
	GravityField &operator=(GravityField &&other) noexcept = default;
	GravityField &operator=(const GravityField &other) = default;
	~GravityField() noexcept override = default;

	GravityField &build(const std::vector<Mass> &masses,
						const std::vector<Mass> &attractors,
						const Params			&params);
	Sample		  at(double x, double y) const noexcept;
	Sample		  direct(double x, double y,
						 const std::vector<Mass> &masses) const noexcept;

	const std::vector<Node> &getNodes() const noexcept;
	double					 getOriginX() const noexcept;
	double					 getOriginY() const noexcept;
	bool					 empty() const noexcept;

	std::string_view className() const noexcept override;
};

#endif // GRAVITYFIELD_HPP
