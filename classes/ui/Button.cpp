#include "Button.hpp"

Button::Button(const std::string &label, const std::function<void()> &onClick,
			   raylib::Vector2 size)
	: UI(raylib::Rectangle(0, 0, size.x, size.y)), _label(label),
	  _onClick(onClick), _hovered(false), _pressed(false) {
}

bool Button::update(raylib::Vector2 mouse, Focus &focus) {
	if (!_visible) return false;
	_hovered = contains(mouse) && focus.isMouseFreeFor(*this);
	if (_hovered && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
		focus.captureMouse(*this);
	_pressed = focus.hasMouse(*this);
	if (_pressed && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
		focus.releaseMouse(*this);
		_pressed = false;
		if (_hovered && _onClick) _onClick();
		return true;
	}
	return _hovered || _pressed;
}

void Button::draw() const {
	if (!_visible) return;
	raylib::Color background = _idleColor;
	if (_hovered) background = _hoverColor;
	if (_pressed) background = _activeColor;

	DrawRectangleRec(_bounds, background);
	DrawRectangleLinesEx(_bounds, 1.0f, _borderColor);
	const int textWidth = MeasureText(_label.c_str(), _fontSize);
	const int textX =
		static_cast<int>(_bounds.x + (_bounds.width - textWidth) / 2);
	const int textY =
		static_cast<int>(_bounds.y + (_bounds.height - _fontSize) / 2);
	DrawText(_label.c_str(), textX, textY, _fontSize, _textColor);
}

const std::string &Button::getLabel() const noexcept {
	return _label;
}

Button &Button::setLabel(const std::string &label) {
	_label = label;
	return *this;
}

Button &Button::setOnClick(const std::function<void()> &onClick) {
	_onClick = onClick;
	return *this;
}

std::string_view Button::className() const noexcept {
	return "Button";
}
