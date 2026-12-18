#ifndef PARTICLE_HPP
#define PARTICLE_HPP

#include <cstdint>

// Plain data so the pool can be uploaded to the GPU as is. The cell (x, y)
// is the authority on where a particle is; the offset is where inside that
// cell it sits, so slow movement accumulates instead of rounding away.
struct Particle {
	std::int32_t  x;
	std::int32_t  y;
	float		  offsetX;
	float		  offsetY;
	float		  velocityX;
	float		  velocityY;
	float		  temperature;
	float		  life;
	std::uint16_t material;
	std::uint8_t  updated;
	std::uint8_t  shade;
};

#endif // PARTICLE_HPP
