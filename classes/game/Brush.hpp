#ifndef BRUSH_HPP
#define BRUSH_HPP

#include "CameraController.hpp"
#include "Notifications.hpp"
#include "Object.hpp"
#include "Settings.hpp"
#include "Vector2.hpp"
#include "World.hpp"

#include <cstddef>
#include <string_view>

// Paints or erases particles under the mouse. A stroke is stamped along the
// line from the last frame's mouse position, so fast strokes leave no gaps.
class Brush : public Object {
  private:
	std::size_t		_material;
	bool			_stroking;
	bool			_warned;
	bool			_picking;
	raylib::Vector2 _last;
	raylib::Vector2 _pickPress;

	static constexpr float _wheelFactor = 1.15f;
	static constexpr float _pickMaxDrag = 5.0f;

	Brush &pickWithMiddleClick(const World &world,
							   const CameraController &camera,
							   bool mouseOverUI);

	Brush &resizeWithWheel(Settings &settings);
	Brush &stamp(World &world, const Settings::Brush &brush,
				 raylib::Vector2 centre, bool erase, Notifications &notes);
	Brush &warnOnce(Notifications &notes, const std::string &text);
	Brush &heat(World &world, const Settings::Brush &brush,
				raylib::Vector2 centre, float celsius);

  public:
	Brush() noexcept;
	Brush(Brush &&other) noexcept = default;
	Brush(const Brush &other) = default;
	Brush &operator=(Brush &&other) noexcept = default;
	Brush &operator=(const Brush &other) = default;
	~Brush() noexcept override = default;

	Brush		&update(World &world, const CameraController &camera,
						Settings &settings, bool mouseOverUI,
						Notifications &notes);
	const Brush &drawPreview(const CameraController &camera,
							 const Settings::Brush &brush) const;

	Brush	   &setMaterial(std::size_t material) noexcept;
	std::size_t getMaterial() const noexcept;
	static bool isErasing() noexcept;

	std::string_view className() const noexcept override;
};

#endif // BRUSH_HPP
