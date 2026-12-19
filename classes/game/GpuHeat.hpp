#ifndef GPUHEAT_HPP
#define GPUHEAT_HPP

#include "HeatEvaluator.hpp"
#include "Object.hpp"

#include <GL/glcorearb.h>

#include <cstddef>
#include <string>
#include <string_view>

// Heat diffusion substeps in a compute shader: one thread per cell, the
// same gather formula as World::diffuseHeat(), ping-pong temperatures, and
// only the temperatures read back. Needs a current GL context with compute.
class GpuHeat : public Object, public HeatEvaluator {
  private:
	enum Slot { Cells, Edges, Ambient, Material, Table, TempA, TempB, Slots };

	GLuint		_program;
	GLuint		_buffers[Slots];
	std::size_t _capacity[Slots];
	GLint		_locations[8];
	GLint		_maxBlockBytes;
	std::string _error;
	float		_lastMs;

	bool upload(int slot, const void *data, std::size_t bytes);

  public:
	GpuHeat();
	GpuHeat(GpuHeat &&other) = delete;
	GpuHeat(const GpuHeat &other) = delete;
	GpuHeat &operator=(GpuHeat &&other) = delete;
	GpuHeat &operator=(const GpuHeat &other) = delete;
	~GpuHeat() noexcept override;

	bool diffuse(const Job &job, std::vector<float> &temperature,
				 std::string &reason) override;

	bool			   isReady() const noexcept;
	const std::string &getError() const noexcept;
	float			   getLastMs() const noexcept;

	std::string_view className() const noexcept override;
};

#endif // GPUHEAT_HPP
