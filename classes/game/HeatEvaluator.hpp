#ifndef HEATEVALUATOR_HPP
#define HEATEVALUATOR_HPP

#include <cstdint>
#include <string>
#include <vector>

// Something that runs the heat diffusion substeps for a packed set of chunks
// (the GPU). World packs the job and keeps the CPU pass as the reference.
//
// Cell codes in `cells` (chunk after chunk, size*size each, row-major):
//   >= 0  index of the particle there (into temperature / material)
//   -1    air at the ambient temperature
//   -2    insulating (a wall, or a particle that isn't updated this tick)
//   <= -10  no particle here, but the neighbour across a wrap edge is
//           particle -(code + 10) (only in out-of-world cells)
// `edges` gives, per chunk, side (0 right, 1 down, 2 left, 3 up) and
// position along the side, the code of the cell just outside the chunk.
class HeatEvaluator {
  public:
	struct Job {
		int						   size = 0;
		int						   chunks = 0;
		int						   substeps = 1;
		float					   rate = 0.0f;
		float					   h = 0.0f;
		float					   air = 0.0f;
		std::vector<std::int32_t>  cells;
		std::vector<std::int32_t>  edges;
		std::vector<float>		   ambient;
		std::vector<float>		   temperature;
		std::vector<std::uint32_t> material;
		std::vector<float>		   conductivity;
		std::vector<float>		   capacity;
		std::vector<float>		   source;
	};

	virtual ~HeatEvaluator() = default;
	virtual bool diffuse(const Job &job, std::vector<float> &temperature,
						 std::string &reason) = 0;
};

#endif // HEATEVALUATOR_HPP
