#ifndef FLUIDEVALUATOR_HPP
#define FLUIDEVALUATOR_HPP

#include <cstdint>
#include <string>
#include <vector>

// Something that runs the M10 neighbour-force pass for a packed set of
// chunks (the GPU, M13). World packs the job and keeps the CPU pass as the
// reference, so World never sees GL.
//
// Each awake chunk is packed with a border of `reach` cells, already
// resolved through the world's edge rules: (size + 2 reach)^2 codes per
// chunk, row-major. A code >= 0 is a compact particle index (into offset,
// velocity, material); -1 is nothing (empty, Void, a missing chunk); -2 is
// a wall (Blocked). `self` has size^2 entries per chunk: the compact index
// of the particle whose force that cell computes, or -1.
class FluidEvaluator {
  public:
	struct ForceJob {
		int						   size = 0;
		int						   chunks = 0;
		int						   reach = 0;
		float					   invDt = 0.0f;
		std::uint32_t			   materials = 0;
		std::vector<std::int32_t>  cells;
		std::vector<std::int32_t>  self;
		std::vector<float>		   offset;	 // x, y per compact particle
		std::vector<float>		   velocity; // x, y per compact particle
		std::vector<std::uint32_t> material;
		// Per material: fluid, liquid, mass, repulsion.
		std::vector<float> materialTable;
		// Per pair [own * materials + other]: cohesion, range, apart,
		// viscosity (as World::computeForces builds them).
		std::vector<float> pairTable;
	};

	virtual ~FluidEvaluator() = default;
	// Forces (x, y per compact particle; zero where no cell asked).
	virtual bool forces(const ForceJob &job, std::vector<float> &out,
						std::string &reason) = 0;
};

#endif // FLUIDEVALUATOR_HPP
