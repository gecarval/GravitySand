#include "Random.hpp"

static std::uint64_t splitMix(std::uint64_t &value) noexcept {
	std::uint64_t z = (value += 0x9E3779B97F4A7C15ull);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}

static std::uint64_t rotl(std::uint64_t value, int shift) noexcept {
	return (value << shift) | (value >> (64 - shift));
}

Random::Random(std::uint64_t seed) noexcept : _state() {
	reseed(seed);
}

Random &Random::reseed(std::uint64_t seed) noexcept {
	for (std::uint64_t &word : _state) word = splitMix(seed);
	return *this;
}

std::uint64_t Random::next() noexcept {
	const std::uint64_t result = rotl(_state[1] * 5, 7) * 9;
	const std::uint64_t shifted = _state[1] << 17;
	_state[2] ^= _state[0];
	_state[3] ^= _state[1];
	_state[1] ^= _state[2];
	_state[0] ^= _state[3];
	_state[2] ^= shifted;
	_state[3] = rotl(_state[3], 45);
	return result;
}

float Random::unit() noexcept {
	return static_cast<float>(next() >> 40) * 0x1.0p-24f;
}

float Random::range(float min, float max) noexcept {
	return min + unit() * (max - min);
}

// Lemire's multiply-shift: no modulo bias.
std::uint32_t Random::below(std::uint32_t bound) noexcept {
	const std::uint64_t product = (next() >> 32) * bound;
	return static_cast<std::uint32_t>(product >> 32);
}

bool Random::chance(float probability) noexcept {
	return unit() < probability;
}

void Random::getState(std::uint64_t state[4]) const noexcept {
	for (int i = 0; i < 4; ++i) state[i] = _state[i];
}

void Random::setState(const std::uint64_t state[4]) noexcept {
	for (int i = 0; i < 4; ++i) _state[i] = state[i];
}
