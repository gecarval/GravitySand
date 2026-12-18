#include "MaterialPalette.hpp"

#include <algorithm>
#include <string>

static const char *kindName(Substance::Kind kind) {
	switch (kind) {
	case Substance::Kind::Solid:
		return "solid";
	case Substance::Kind::Liquid:
		return "liquid";
	case Substance::Kind::Gas:
		return "gas";
	}
	return "";
}

MaterialPalette::MaterialPalette(const MaterialRegistry &materials,
								 const Getter			&getSelected,
								 const Setter			&onSelect)
	: UI(raylib::Rectangle(0, 0, 0, 0)), _materials(materials),
	  _getSelected(getSelected), _onSelect(onSelect), _hovered(_none) {
	const float count = static_cast<float>(_materials.size());
	const float swatches = 2 * _padding + count * _swatch + (count - 1) * _gap;
	setSize(raylib::Vector2(std::max(swatches, _minWidth),
							2 * _padding + _swatch + _captionHeight));
}

const char *MaterialPalette::hotkeyLabel(std::size_t index) noexcept {
	static const char *labels[] = {"1", "2", "3", "4", "5",
								   "6", "7", "8", "9", "0"};
	return index < std::size(labels) ? labels[index] : "";
}

raylib::Rectangle
MaterialPalette::swatchBounds(std::size_t index) const noexcept {
	return raylib::Rectangle(
		_bounds.x + _padding + static_cast<float>(index) * (_swatch + _gap),
		_bounds.y + _padding, _swatch, _swatch);
}

std::size_t MaterialPalette::swatchAt(raylib::Vector2 point) const noexcept {
	for (std::size_t i = 0; i < _materials.size(); ++i)
		if (CheckCollisionPointRec(point, swatchBounds(i))) return i;
	return _none;
}

bool MaterialPalette::update(raylib::Vector2 mouse, Focus &focus) {
	if (!_visible) return false;
	_hovered = focus.isMouseFreeFor(*this) ? swatchAt(mouse) : _none;
	if (_hovered != _none && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
		_onSelect)
		_onSelect(_hovered);
	return contains(mouse);
}

void MaterialPalette::draw() const {
	if (!_visible) return;
	DrawRectangleRec(_bounds, _panelColor);
	DrawRectangleLinesEx(_bounds, 1.0f, _borderColor);
	const std::size_t selected = _getSelected ? _getSelected() : 0;
	for (std::size_t i = 0; i < _materials.size(); ++i) {
		const raylib::Rectangle swatch = swatchBounds(i);
		DrawRectangleRec(swatch, _materials.at(i).getProperties().color);
		const raylib::Color outline = i == selected	  ? _activeColor
									  : i == _hovered ? _textColor
													  : _borderColor;
		DrawRectangleLinesEx(swatch, i == selected ? 3.0f : 1.0f, outline);
		const char *key = hotkeyLabel(i);
		if (*key == '\0') continue;
		DrawRectangle(static_cast<int>(swatch.x + 1),
					  static_cast<int>(swatch.y + 1), 12, 13,
					  raylib::Color(0, 0, 0, 150));
		DrawText(key, static_cast<int>(swatch.x + 3),
				 static_cast<int>(swatch.y + 1), 12, _textColor);
	}
	const std::size_t shown = _hovered != _none ? _hovered : selected;
	if (shown >= _materials.size()) return;
	const Substance	 &material = _materials.at(shown);
	const std::string caption =
		material.getName() + " (" + kindName(material.getKind()) + ")" +
		"   Shift: erase   Ctrl+wheel: size";
	DrawText(caption.c_str(), static_cast<int>(_bounds.x + _padding),
			 static_cast<int>(_bounds.y + _padding + _swatch + 4), _fontSize,
			 _textColor);
}

std::string_view MaterialPalette::className() const noexcept {
	return "MaterialPalette";
}
