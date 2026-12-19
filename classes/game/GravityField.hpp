#ifndef GRAVITYFIELD_HPP
#define GRAVITYFIELD_HPP

#include "Object.hpp"

#include <cstdint>
#include <string>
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
	struct Item {
		float x;
		float y;
		float mass;
	};
	std::vector<Item> _items; // build scratch, kept to reuse its memory
	std::int32_t buildRange(float centreX, float centreY, float half, int depth,
							Item *begin, Item *end);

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
	const std::vector<Mass> &getAttractors() const noexcept;
	const Params			&getParams() const noexcept;
	double					 getOriginX() const noexcept;
	double					 getOriginY() const noexcept;
	bool					 empty() const noexcept;

	std::string_view className() const noexcept override;
};

static_assert(sizeof(GravityField::Node) == 44,
			  "Node is uploaded to an std430 buffer as is");

// Something that evaluates a built field at many points at once (the GPU).
// Points are relative to the tree origin. Returns false with a reason when
// it can't, and the caller falls back to the CPU.
class FieldEvaluator {
  public:
	struct Point {
		float x;
		float y;
	};

	virtual ~FieldEvaluator() = default;
	// Builds the tree from the masses itself (on the GPU) and evaluates it.
	// Masses and points are relative to (originX, originY).
	virtual bool evaluateMasses(const std::vector<GravityField::Mass> &masses,
								const std::vector<GravityField::Mass> &attractors,
								const GravityField::Params			&params,
								double originX, double originY,
								const std::vector<Point>			  &points,
								std::vector<GravityField::Sample>	  &samples,
								std::string						  &reason) {
		(void)masses, (void)attractors, (void)params, (void)originX,
			(void)originY, (void)points, (void)samples;
		reason = "can't build the tree";
		return false;
	}
	virtual bool evaluate(const GravityField					 &field,
						  const std::vector<Point>				 &points,
						  std::vector<GravityField::Sample>		 &samples,
						  std::string							 &reason) = 0;
};

#endif // GRAVITYFIELD_HPP
