#ifndef GPUGRAVITY_HPP
#define GPUGRAVITY_HPP

#include "GpuTree.hpp"
#include "GravityField.hpp"
#include "Object.hpp"

#include <GL/glcorearb.h>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Walks the Barnes–Hut tree in a compute shader. The flat tree, the sample
// points and the attractors go up as std430 buffers; only the samples
// (acceleration and potential) come back. Needs a current GL context with
// compute (gl::load() succeeded). The CPU walk stays the reference.
class GpuGravity : public Object, public FieldEvaluator {
  private:
	GLuint		_program;
	GLuint		_buffers[4];
	std::size_t _capacity[4];
	GLint		_count;
	GLint		_attractorCount;
	GLint		_nodeCount;
	GLint		_g;
	GLint		_inverseTheta;
	GLint		_soft2;
	GLint		_maxBlockBytes;
	std::string _error;
	float		_lastMs;
	std::unique_ptr<GpuTree> _tree;

	static constexpr unsigned _groupSize = 64;

	bool upload(int slot, const void *data, std::size_t bytes);

  public:
	GpuGravity();
	GpuGravity(GpuGravity &&other) = delete;
	GpuGravity(const GpuGravity &other) = delete;
	GpuGravity &operator=(GpuGravity &&other) = delete;
	GpuGravity &operator=(const GpuGravity &other) = delete;
	~GpuGravity() noexcept override;

	bool evaluate(const GravityField &field, const std::vector<Point> &points,
				  std::vector<GravityField::Sample> &samples,
				  std::string						&reason) override;

	bool evaluateMasses(const std::vector<GravityField::Mass> &masses,
						const std::vector<GravityField::Mass> &attractors,
						const GravityField::Params &params, double originX,
						double originY, const std::vector<Point> &points,
						std::vector<GravityField::Sample> &samples,
						std::string &reason) override;

	bool			   isReady() const noexcept;
	const std::string &getError() const noexcept;
	float			   getLastMs() const noexcept;
	std::size_t		   getMaxBlockBytes() const noexcept;
	GpuGravity		  &limitBlockBytes(std::size_t bytes) noexcept;

	std::string_view className() const noexcept override;
};

#endif // GPUGRAVITY_HPP
