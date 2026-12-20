#ifndef GPUFLUIDS_HPP
#define GPUFLUIDS_HPP

#include "FluidEvaluator.hpp"
#include "Object.hpp"

#include <GL/glcorearb.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// The M10 neighbour-force pass in a compute shader (M13): one thread per
// cell of the packed chunks, the same window loop and force law as
// World::computeForces(), only the forces read back. Needs a current GL
// context with compute.
class GpuFluids : public Object, public FluidEvaluator {
  private:
	enum PressureSlot {
		Neighbour,
		Coef,
		Diag,
		Rhs,
		Colour,
		Pressure,
		PressureSlots
	};
	enum Slot {
		Cells,
		Self,
		Offset,
		Velocity,
		Material,
		MaterialTable,
		PairTable,
		Out,
		Slots
	};

	GLuint		_program;
	GLuint		_buffers[Slots];
	std::size_t _capacity[Slots];
	GLuint		_pressureProgram;
	GLuint		_pressureBuffers[PressureSlots];
	std::size_t _pressureCapacity[PressureSlots];
	GLint		_pressureLocations[2];
	// The last pressure system's structure, to skip re-uploading it while
	// the liquid's cells haven't changed (only rhs and p change per tick).
	std::vector<std::int32_t> _lastNeighbour;
	std::vector<float>		  _lastCoef;
	std::vector<float>		  _lastDiag;
	std::vector<std::int32_t> _lastColour;
	GLint		_locations[6];
	GLint		_maxBlockBytes;
	std::string _error;
	float		_lastMs;

	bool upload(int slot, const void *data, std::size_t bytes);
	bool uploadTo(GLuint buffer, std::size_t &capacity, const void *data,
				  std::size_t bytes);

  public:
	GpuFluids();
	GpuFluids(GpuFluids &&other) = delete;
	GpuFluids(const GpuFluids &other) = delete;
	GpuFluids &operator=(GpuFluids &&other) = delete;
	GpuFluids &operator=(const GpuFluids &other) = delete;
	~GpuFluids() noexcept override;

	bool forces(const ForceJob &job, std::vector<float> &out,
				std::string &reason) override;
	bool pressure(const PressureJob &job, std::vector<float> &p,
				  std::string &reason) override;

	bool			   isReady() const noexcept;
	const std::string &getError() const noexcept;
	float			   getLastMs() const noexcept;

	std::string_view className() const noexcept override;
};

#endif // GPUFLUIDS_HPP
