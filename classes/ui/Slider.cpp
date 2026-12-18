#include "Slider.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

Slider::Slider(const std::string &label, float min, float max, float step,
			   const std::function<float()>		&getValue,
			   const std::function<void(float)> &setValue, raylib::Vector2 size)
	: UI(raylib::Rectangle(0, 0, size.x, size.y)), _label(label),
	  _min(std::min(min, max)), _max(std::max(min, max)), _step(step),
	  _getValue(getValue), _setValue(setValue), _hovered(false),
	  _valueHovered(false), _dragging(false), _editing(false) {
}

float Slider::valueAt(float mouseX) const noexcept {
	const float ratio =
		std::clamp((mouseX - _bounds.x) / _bounds.width, 0.0f, 1.0f);
	float value = _min + ratio * (_max - _min);
	if (_step > 0.0f) value = _min + std::round((value - _min) / _step) * _step;
	return std::clamp(value, _min, _max);
}

int Slider::decimals() const noexcept {
	if (_step >= 1.0f) return 0;
	if (_step >= 0.1f) return 1;
	if (_step >= 0.01f) return 2;
	if (_step >= 0.001f) return 3;
	return 4;
}

std::string Slider::formatValue(float value) const {
	std::string		  text = TextFormat("%.4f", value);
	const std::size_t dot = text.find('.');
	const std::size_t minLength = dot + 1 + decimals();
	while (text.size() > minLength && text.back() == '0') text.pop_back();
	if (text.back() == '.') text.pop_back();
	return text;
}

raylib::Rectangle Slider::valueBox() const noexcept {
	return raylib::Rectangle(_bounds.x + _bounds.width - _valueBoxWidth,
							 _bounds.y - 2.0f, _valueBoxWidth,
							 _fontSize + 4.0f);
}

bool Slider::acceptsCharacter(int character) const noexcept {
	if (character >= '0' && character <= '9') return true;
	if (character == '.') return _input.find('.') == std::string::npos;
	if (character == '-') return _input.empty();
	return false;
}

Slider &Slider::startEditing(Focus &focus) {
	if (!focus.captureKeyboard(*this)) return *this;
	_editing = true;
	_input = formatValue(getValue());
	return *this;
}

Slider &Slider::stopEditing(Focus &focus) noexcept {
	focus.releaseKeyboard(*this);
	_editing = false;
	return *this;
}

Slider &Slider::applyInput(Focus &focus) {
	char	   *end = nullptr;
	const float typed = std::strtof(_input.c_str(), &end);
	const bool	isNumber = end != _input.c_str();
	if (isNumber && _setValue) {
		_setValue(typed);
		const float applied = getValue();
		_min = std::min(_min, applied);
		_max = std::max(_max, applied);
	}
	return stopEditing(focus);
}

Slider &Slider::handleTyping(raylib::Vector2 mouse, Focus &focus) {
	const bool clickedAway = IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
							 !CheckCollisionPointRec(mouse, valueBox());
	if (clickedAway || IsKeyPressed(KEY_ESCAPE)) return stopEditing(focus);
	if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER))
		return applyInput(focus);
	if (IsKeyPressed(KEY_BACKSPACE) && !_input.empty()) _input.pop_back();
	for (int character = GetCharPressed(); character != 0;
		 character = GetCharPressed())
		if (acceptsCharacter(character))
			_input.push_back(static_cast<char>(character));
	return *this;
}

Slider &Slider::handleDragging(raylib::Vector2 mouse, Focus &focus) {
	if (_hovered && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
		focus.captureMouse(*this);
	if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) focus.releaseMouse(*this);
	_dragging = focus.hasMouse(*this);
	if (_dragging && _setValue) _setValue(valueAt(mouse.x));
	return *this;
}

bool Slider::update(raylib::Vector2 mouse, Focus &focus) {
	if (!_visible) return false;
	const bool mouseFree = focus.isMouseFreeFor(*this);
	_hovered = mouseFree && contains(mouse);
	_valueHovered = mouseFree && CheckCollisionPointRec(mouse, valueBox());
	_editing = focus.hasKeyboard(*this);

	if (_editing) {
		handleTyping(mouse, focus);
		return true;
	}
	if (_valueHovered && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
		startEditing(focus);
		return true;
	}
	handleDragging(mouse, focus);
	return _hovered || _dragging;
}

const Slider &Slider::drawValue(float value) const {
	const raylib::Rectangle box = valueBox();
	const std::string		text = _editing ? _input + "_" : formatValue(value);
	const int				textWidth = MeasureText(text.c_str(), _fontSize);
	const int textX = static_cast<int>(box.x + box.width) - textWidth;
	const int textY = static_cast<int>(_bounds.y);

	if (_editing) {
		DrawRectangleRec(box, _idleColor);
		DrawRectangleLinesEx(box, 1.0f, _activeColor);
	} else if (_valueHovered) {
		DrawRectangleLinesEx(box, 1.0f, _borderColor);
	}
	DrawText(text.c_str(), textX - 3, textY, _fontSize, _textColor);
	return *this;
}

void Slider::draw() const {
	if (!_visible) return;
	const float value = getValue();
	const float ratio = (_max > _min) ? (value - _min) / (_max - _min) : 0.0f;

	DrawText(_label.c_str(), static_cast<int>(_bounds.x),
			 static_cast<int>(_bounds.y), _fontSize, _textColor);
	drawValue(value);

	const raylib::Rectangle track(_bounds.x, _bounds.y + _trackOffset,
								  _bounds.width, _trackHeight);
	const raylib::Rectangle filled(track.x, track.y,
								   track.width * std::clamp(ratio, 0.0f, 1.0f),
								   track.height);
	DrawRectangleRec(track, _idleColor);
	DrawRectangleRec(filled, _activeColor);

	const raylib::Vector2 knob(track.x + filled.width,
							   track.y + track.height / 2);
	const raylib::Color	  knobColor =
		(_hovered || _dragging) ? _textColor : _borderColor;
	DrawCircleV(knob, _knobRadius, knobColor);
}

float Slider::getValue() const {
	if (!_getValue) return _min;
	return _getValue();
}

Slider &Slider::setMin(float min) noexcept {
	_min = std::min(min, _max);
	return *this;
}

std::string_view Slider::className() const noexcept {
	return "Slider";
}
