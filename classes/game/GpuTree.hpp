#ifndef GPUTREE_HPP
#define GPUTREE_HPP

#include "GravityField.hpp"
#include "Object.hpp"

#include <GL/glcorearb.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// Builds the gravity tree on the GPU and walks it there: a linear BVH
// (Karras 2012). Masses get 32-bit Morton codes, a 4-pass radix sort orders
// them, every internal node finds its range and split in parallel, and a
// bottom-up pass with atomic counters fills in each node's mass, centre of
// mass and bounds. The walk uses the same opening rule as the CPU quadtree
// (size over θ plus the offset of the centre of mass), on tight boxes.
// Nothing comes back to the CPU but the samples.
class GpuTree : public Object {
  public:
	struct Root {
		float		mass = 0.0f;
		float		x = 0.0f;
		float		y = 0.0f;
		std::size_t internalNodes = 0;
	};

  private:
	enum Program { Morton, Histogram, Scan, Scatter, Karras, BottomUp, Walk, Programs };
	enum Slot {
		Masses,
		KeysA,
		KeysB,
		ValuesA,
		ValuesB,
		Counts,
		Nodes,
		LeafParents,
		Flags,
		Points,
		Results,
		Attractors,
		Slots
	};

	GLuint		_programs[Programs];
	GLuint		_buffers[Slots];
	std::size_t _capacity[Slots];
	GLint		_maxBlockBytes;
	std::string _error;
	float		_lastMs;
	std::size_t _lastMasses;

	bool  upload(int slot, const void *data, std::size_t bytes);
	void  bind(int slot, GLuint binding);
	GLint uniform(Program program, const char *name) const;
	void  dispatch(Program program, std::size_t threads, unsigned group);

  public:
	GpuTree();
	GpuTree(GpuTree &&other) = delete;
	GpuTree(const GpuTree &other) = delete;
	GpuTree &operator=(GpuTree &&other) = delete;
	GpuTree &operator=(const GpuTree &other) = delete;
	~GpuTree() noexcept override;

	// Masses and points are relative to (originX, originY).
	bool evaluate(const std::vector<GravityField::Mass> &masses,
				  const std::vector<GravityField::Mass> &attractors,
				  const GravityField::Params &params, double originX,
				  double originY, const std::vector<FieldEvaluator::Point> &points,
				  std::vector<GravityField::Sample> &samples, std::string &reason);
	Root	 readRoot();
	GpuTree &limitBlockBytes(std::size_t bytes) noexcept;

	bool			   isReady() const noexcept;
	const std::string &getError() const noexcept;
	float			   getLastMs() const noexcept;

	std::string_view className() const noexcept override;
};

#endif // GPUTREE_HPP
