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

	// The liquid pressure system (M11) for the solved cells, flattened:
	// diag[i] p[i] - sum_k coef[4i+k] p[neighbour[4i+k]] = rhs[i], with
	// neighbour -1 where a face carries no solved neighbour. `colour` is
	// the cell's global (x + y) parity: red-black sweeps, each colour
	// reading only the other, so the result doesn't depend on the order.
	struct PressureJob {
		int						  iterations = 0;
		std::vector<std::int32_t> neighbour;
		std::vector<float>		  coef;
		std::vector<float>		  diag;
		std::vector<float>		  rhs;
		std::vector<float>		  p; // warm start
		std::vector<std::int32_t> colour;
	};

	virtual ~FluidEvaluator() = default;
	virtual bool pressure(const PressureJob &job, std::vector<float> &p,
						  std::string &reason) = 0;
	// Forces (x, y per compact particle; zero where no cell asked).
	virtual bool forces(const ForceJob &job, std::vector<float> &out,
						std::string &reason) = 0;
};

#endif // FLUIDEVALUATOR_HPP
