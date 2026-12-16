#include "ContextMenu.hpp"

#include <algorithm>

ContextMenu::ContextMenu() : UI(raylib::Rectangle(0, 0, 0, 0)) {
	_visible = false;
	layout();
}

ContextMenu &ContextMenu::layout() {
	float cursorY = _bounds.y + _padding;
	for (Button &item : _items) {
		item.setPosition(raylib::Vector2(_bounds.x + _padding, cursorY));
		cursorY += _itemHeight;
	}
	setSize(raylib::Vector2(_itemWidth + 2 * _padding,
							cursorY - _bounds.y + _padding));
	return *this;
}

ContextMenu &ContextMenu::addItem(const std::string			  &label,
								  const std::function<void()> &action) {
	_items.emplace_back(label, action,
						raylib::Vector2(_itemWidth, _itemHeight));
	return layout();
}

ContextMenu &ContextMenu::open(raylib::Vector2 position) {
	const float maxX = static_cast<float>(GetScreenWidth()) - _bounds.width;
	const float maxY = static_cast<float>(GetScreenHeight()) - _bounds.height;
	position.x = std::clamp(position.x, 0.0f, std::max(maxX, 0.0f));
	position.y = std::clamp(position.y, 0.0f, std::max(maxY, 0.0f));
	setPosition(position);
	_visible = true;
	return *this;
}

ContextMenu &ContextMenu::close() noexcept {
	_visible = false;
	return *this;
}

bool ContextMenu::update(raylib::Vector2 mouse, Focus &focus) {
	if (!_visible) return false;
	const bool inside = contains(mouse);
	if (!inside && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
		close();
		return true;
	}
	for (Button &item : _items) item.update(mouse, focus);
	if (inside && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) close();
	return inside;
}

void ContextMenu::draw() const {
	if (!_visible) return;
	DrawRectangleRec(_bounds, _panelColor);
	DrawRectangleLinesEx(_bounds, 1.0f, _borderColor);
	for (const Button &item : _items) item.draw();
}

ContextMenu &ContextMenu::setPosition(raylib::Vector2 position) {
	UI::setPosition(position);
	return layout();
}

std::string_view ContextMenu::className() const noexcept {
	return "ContextMenu";
}
