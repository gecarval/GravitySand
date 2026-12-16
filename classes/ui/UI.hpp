#ifndef UI_HPP
#define UI_HPP

#include "Color.hpp"
#include "Focus.hpp"
#include "Object.hpp"
#include "Rectangle.hpp"
#include "Vector2.hpp"

#include <string_view>

class UI : public Object {
  protected:
	raylib::Rectangle _bounds;
	bool			  _visible;
	// Visible area in this widget's coordinates; empty means the screen.
	raylib::Rectangle _viewport;

	static constexpr int		   _fontSize = 14;
	static constexpr raylib::Color _panelColor = raylib::Color(28, 28, 34, 235);
	static constexpr raylib::Color _titleColor = raylib::Color(48, 48, 60, 255);
	static constexpr raylib::Color _idleColor = raylib::Color(58, 58, 72, 255);
	static constexpr raylib::Color _hoverColor = raylib::Color(78, 78, 98, 255);
	static constexpr raylib::Color _activeColor =
		raylib::Color(100, 120, 200, 255);
	static constexpr raylib::Color _borderColor =
		raylib::Color(90, 90, 110, 255);
	static constexpr raylib::Color _textColor =
		raylib::Color(230, 230, 235, 255);

  public:
	explicit UI(raylib::Rectangle bounds) noexcept;
	UI(UI &&other) noexcept = default;
	UI(const UI &other) noexcept = default;
	UI &operator=(UI &&other) noexcept = default;
	UI &operator=(const UI &other) noexcept = default;
	~UI() noexcept override = default;

	virtual bool update(raylib::Vector2 mouse, Focus &focus) = 0;
	virtual void draw() const = 0;
	virtual void drawOverlay() const;
	virtual UI	&setPosition(raylib::Vector2 position);

	UI				 &setSize(raylib::Vector2 size) noexcept;
	raylib::Rectangle getBounds() const noexcept;
	raylib::Vector2	  getPosition() const noexcept;
	raylib::Vector2	  getSize() const noexcept;
	bool			  contains(raylib::Vector2 point) const noexcept;
	bool			  isVisible() const noexcept;
	UI				 &setVisible(bool visible) noexcept;
	UI				 &setViewport(raylib::Rectangle viewport) noexcept;
	raylib::Rectangle getViewport() const noexcept;

	std::string_view className() const noexcept override;
};

#endif // UI_HPP
