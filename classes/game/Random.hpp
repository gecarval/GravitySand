#ifndef RANDOM_HPP
#define RANDOM_HPP

#include <cstdint>

// xoshiro256**: same sequence on every compiler and standard library, unlike
// the std distributions, so a seed always replays the same world.
class Random {
  private:
	std::uint64_t _state[4];

  public:
	explicit Random(std::uint64_t seed = 0) noexcept;

	Random		 &reseed(std::uint64_t seed) noexcept;
	std::uint64_t next() noexcept;
	float		  unit() noexcept;
	float		  range(float min, float max) noexcept;
	std::uint32_t below(std::uint32_t bound) noexcept;
	bool		  chance(float probability) noexcept;

	// For saving and loading a world mid-run.
	void getState(std::uint64_t state[4]) const noexcept;
	void setState(const std::uint64_t state[4]) noexcept;
};

#endif // RANDOM_HPP
