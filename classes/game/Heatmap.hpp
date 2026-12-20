#ifndef HEATMAP_HPP
#define HEATMAP_HPP

#include "Color.hpp"

#include <algorithm>
#include <array>
#include <cmath>

// Value-to-colour ramps for the debug render modes and their legend.
namespace Heatmap {

inline constexpr float minTemperature = -50.0f;
inline constexpr float maxTemperature = 2000.0f;
inline constexpr float maxSpeed = 120.0f;
inline constexpr float minDensityLog = -4.0f;
inline constexpr float maxDensityLog = 1.0f;
inline constexpr float maxForce = 100.0f;
inline constexpr float maxPressure = 2000.0f; // about 40 rows of water

inline raylib::Color sample(float t) {
	static constexpr std::array<::Color, 5> stops = {{
		{20, 30, 120, 255},
		{40, 150, 220, 255},
		{90, 200, 90, 255},
		{240, 200, 40, 255},
		{230, 50, 30, 255},
	}};
	t = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(stops.size() - 1);
	const std::size_t index =
		std::min(static_cast<std::size_t>(t), stops.size() - 2);
	const float		  f = t - static_cast<float>(index);
	const ::Color	  a = stops[index];
	const ::Color	  b = stops[index + 1];
	const auto		  mix = [f](unsigned char x, unsigned char y) {
		 return static_cast<unsigned char>(x + (y - x) * f);
	};
	return raylib::Color(mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b), 255);
}

inline float temperature(float celsius) {
	return std::sqrt(std::clamp((celsius - minTemperature) /
									(maxTemperature - minTemperature),
								0.0f, 1.0f));
}

inline float speed(float cellsPerSecond) {
	return std::clamp(cellsPerSecond / maxSpeed, 0.0f, 1.0f);
}

// Square root, so the weak cohesion pulls still show next to repulsion.
inline float pressure(float p) {
	return std::sqrt(std::clamp(p / maxPressure, 0.0f, 1.0f));
}

inline float force(float cellsPerSecond2) {
	return std::sqrt(std::clamp(cellsPerSecond2 / maxForce, 0.0f, 1.0f));
}

inline float density(float value) {
	const float logValue = std::log10(std::max(value, 1e-6f));
	return std::clamp((logValue - minDensityLog) /
						  (maxDensityLog - minDensityLog),
					  0.0f, 1.0f);
}

} // namespace Heatmap

#endif // HEATMAP_HPP
