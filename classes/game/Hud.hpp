#ifndef HUD_HPP
#define HUD_HPP

#include "CameraController.hpp"
#include "Object.hpp"
#include "Settings.hpp"
#include "SimClock.hpp"
#include "World.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Debug overlay (top right) and status bar (bottom) drawn over the world.
class Hud : public Object {
  public:
	struct Frame {
		const World			   &world;
		const SimClock		   &clock;
		const CameraController &camera;
		const Settings		   &settings;
		std::size_t				brushMaterial;
		bool					gpuCompute;
		std::string				gpuError;
		bool					showHelp;
		bool					following;
	};

	static constexpr float barHeight = 24.0f;

  private:
	static constexpr int   _fontSize = 14;
	static constexpr float _margin = 10.0f;
	static constexpr float _lineGap = 4.0f;
	static constexpr int   _widthStep = 40;
	static constexpr float _shrinkAfter = 3.0f;

	// The overlay's width only changes in steps, grows at once and shrinks
	// after a while, so numbers changing every frame don't resize it.
	mutable int	  _overlayWidth = 0;
	mutable float _overlayShrink = 0.0f;

	std::string pointerText(const Frame &frame) const;
	std::string particleText(const Frame &frame, std::int64_t cellX,
							 std::int64_t cellY) const;
	std::string stateText(const Frame &frame) const;
	std::string reactionText(const Frame &frame) const;
	std::string gravityText(const Frame &frame) const;
	std::vector<std::string> computeLines(const Frame &frame) const;
	const Hud  &drawOverlay(const Frame &frame) const;
	const Hud  &drawStatusBar(const Frame &frame) const;
	const Hud  &drawLegend(const Frame &frame) const;
	const Hud  &drawHelp(const Frame &frame) const;
	const Hud  &drawInspector(const Frame &frame) const;

  public:
	Hud() = default;
	Hud(Hud &&other) noexcept = default;
	Hud(const Hud &other) = default;
	Hud &operator=(Hud &&other) noexcept = default;
	Hud &operator=(const Hud &other) = default;
	~Hud() noexcept override = default;

	const Hud &draw(const Frame &frame) const;

	static std::int64_t floorDiv(std::int64_t value, std::int64_t divisor);

	std::string_view className() const noexcept override;
};

#endif // HUD_HPP
