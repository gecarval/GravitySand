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
	// 1 + index into World's bodies, 0 for a loose particle. Its velocity
	// is relative to its body's.
	std::uint16_t body;

	static constexpr std::uint8_t parityBit = 1u << 0;
	static constexpr std::uint8_t flowBit = 1u << 1;
	static constexpr std::uint8_t downShift = 2;
	static constexpr std::uint8_t downMask = 7u << downShift;
	static constexpr std::uint8_t downValidBit = 1u << 5;

	// The gravity direction (0..7) chosen last tick, for hysteresis.
	bool hasDown() const noexcept { return (state & downValidBit) != 0; }
	int	 down() const noexcept { return (state & downMask) >> downShift; }
	void setDown(int direction) noexcept {
		state = static_cast<std::uint8_t>(
			(state & ~downMask) | downValidBit |
			((static_cast<unsigned>(direction) & 7u) << downShift));
	}

	int	 flow() const noexcept { return (state & flowBit) ? -1 : 1; }
	void setFlow(int direction) noexcept {
		state = static_cast<std::uint8_t>(direction < 0 ? state | flowBit
														: state & ~flowBit);
	}
};

static_assert(sizeof(Particle) == 40);

#endif // PARTICLE_HPP
