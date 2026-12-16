#include "UI.hpp"

UI::UI(raylib::Rectangle bounds) noexcept
	: _bounds(bounds), _visible(true), _viewport(0, 0, 0, 0) {
}

void UI::drawOverlay() const {
}

UI &UI::setPosition(raylib::Vector2 position) {
	_bounds.x = position.x;
	_bounds.y = position.y;
	return *this;
}

UI &UI::setSize(raylib::Vector2 size) noexcept {
	_bounds.width = size.x;
	_bounds.height = size.y;
	return *this;
}

raylib::Rectangle UI::getBounds() const noexcept {
	return _bounds;
}

raylib::Vector2 UI::getPosition() const noexcept {
	return raylib::Vector2(_bounds.x, _bounds.y);
}

raylib::Vector2 UI::getSize() const noexcept {
	return raylib::Vector2(_bounds.width, _bounds.height);
}

bool UI::contains(raylib::Vector2 point) const noexcept {
	return CheckCollisionPointRec(point, _bounds);
}

bool UI::isVisible() const noexcept {
	return _visible;
}

UI &UI::setVisible(bool visible) noexcept {
	_visible = visible;
	return *this;
}

UI &UI::setViewport(raylib::Rectangle viewport) noexcept {
	_viewport = viewport;
	return *this;
}

raylib::Rectangle UI::getViewport() const noexcept {
	if (_viewport.width > 0.0f && _viewport.height > 0.0f) return _viewport;
	return raylib::Rectangle(0, 0, static_cast<float>(GetScreenWidth()),
							 static_cast<float>(GetScreenHeight()));
}

std::string_view UI::className() const noexcept {
	return "UI";
}
