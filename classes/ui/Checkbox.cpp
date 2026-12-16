#include "Checkbox.hpp"

Checkbox::Checkbox(const std::string			   &label,
				   const std::function<bool()>	   &getValue,
				   const std::function<void(bool)> &setValue,
				   raylib::Vector2					size)
	: UI(raylib::Rectangle(0, 0, size.x, size.y)), _label(label),
	  _getValue(getValue), _setValue(setValue), _hovered(false),
	  _pressed(false) {
}

raylib::Rectangle Checkbox::box() const noexcept {
	return raylib::Rectangle(_bounds.x,
							 _bounds.y + (_bounds.height - _boxSize) / 2,
							 _boxSize, _boxSize);
}

// The whole row (box and label) is clickable; it toggles on release while
// still hovered, like Button.
bool Checkbox::update(raylib::Vector2 mouse, Focus &focus) {
	if (!_visible) return false;
	_hovered = contains(mouse) && focus.isMouseFreeFor(*this);
	if (_hovered && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
		focus.captureMouse(*this);
	_pressed = focus.hasMouse(*this);
	if (_pressed && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
		focus.releaseMouse(*this);
		_pressed = false;
		if (_hovered && _setValue) _setValue(!getValue());
		return true;
	}
	return _hovered || _pressed;
}

void Checkbox::draw() const {
	if (!_visible) return;
	const raylib::Rectangle square = box();
	raylib::Color			background = _idleColor;
	if (_hovered) background = _hoverColor;
	if (_pressed) background = _activeColor;

	DrawRectangleRec(square, background);
	DrawRectangleLinesEx(square, 1.0f, _borderColor);
	if (getValue()) {
		constexpr float inset = 4.0f;
		DrawRectangleRec(raylib::Rectangle(square.x + inset, square.y + inset,
										   square.width - 2 * inset,
										   square.height - 2 * inset),
						 _activeColor);
	}
	const int textX = static_cast<int>(square.x + square.width + _labelGap);
	const int textY =
		static_cast<int>(_bounds.y + (_bounds.height - _fontSize) / 2);
	DrawText(_label.c_str(), textX, textY, _fontSize, _textColor);
}

bool Checkbox::getValue() const {
	return _getValue ? _getValue() : false;
}

std::string_view Checkbox::className() const noexcept {
	return "Checkbox";
}
