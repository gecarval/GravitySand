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
	std::uint8_t  state;
	std::uint8_t  shade;
	std::uint8_t  still;

	static constexpr std::uint8_t parityBit = 1u << 0;
	static constexpr std::uint8_t flowBit = 1u << 1;

	int	 flow() const noexcept { return (state & flowBit) ? -1 : 1; }
	void setFlow(int direction) noexcept {
		state = static_cast<std::uint8_t>(direction < 0 ? state | flowBit
														: state & ~flowBit);
	}
};

static_assert(sizeof(Particle) == 40);

#endif // PARTICLE_HPP
