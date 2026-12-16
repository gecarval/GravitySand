#include "TabBar.hpp"

TabBar::TabBar(const std::vector<std::string>		  &labels,
			   const std::function<void(std::size_t)> &onSelect,
			   raylib::Vector2						   size)
	: UI(raylib::Rectangle(0, 0, size.x, size.y)), _labels(labels),
	  _onSelect(onSelect), _selected(0), _hovered(_none) {
}

float TabBar::labelWidth(std::size_t index) const noexcept {
	return static_cast<float>(MeasureText(_labels[index].c_str(), _fontSize));
}

float TabBar::tabWidth(std::size_t index) const noexcept {
	float totalLabelWidth = 0.0f;
	for (std::size_t i = 0; i < _labels.size(); ++i)
		totalLabelWidth += labelWidth(i);
	const float spare = _bounds.width - totalLabelWidth;
	return labelWidth(index) + spare / static_cast<float>(_labels.size());
}

raylib::Rectangle TabBar::tabBounds(std::size_t index) const noexcept {
	float x = _bounds.x;
	for (std::size_t i = 0; i < index; ++i) x += tabWidth(i);
	return raylib::Rectangle(x, _bounds.y, tabWidth(index), _bounds.height);
}

std::size_t TabBar::tabAt(raylib::Vector2 point) const noexcept {
	for (std::size_t i = 0; i < _labels.size(); ++i)
		if (CheckCollisionPointRec(point, tabBounds(i))) return i;
	return _none;
}

bool TabBar::update(raylib::Vector2 mouse, Focus &focus) {
	if (!_visible || _labels.empty()) return false;
	_hovered = focus.isMouseFreeFor(*this) ? tabAt(mouse) : _none;
	if (_hovered != _none && IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
		select(_hovered);
	return _hovered != _none;
}

void TabBar::draw() const {
	if (!_visible) return;
	for (std::size_t i = 0; i < _labels.size(); ++i) {
		const raylib::Rectangle tab = tabBounds(i);
		raylib::Color			background = _idleColor;
		if (i == _hovered) background = _hoverColor;
		if (i == _selected) background = _activeColor;

		DrawRectangleRec(tab, background);
		DrawRectangleLinesEx(tab, 1.0f, _borderColor);
		const int textWidth = MeasureText(_labels[i].c_str(), _fontSize);
		const int textX = static_cast<int>(tab.x + (tab.width - textWidth) / 2);
		const int textY =
			static_cast<int>(tab.y + (tab.height - _fontSize) / 2);
		DrawText(_labels[i].c_str(), textX, textY, _fontSize, _textColor);
	}
}

std::size_t TabBar::getSelected() const noexcept {
	return _selected;
}

TabBar &TabBar::select(std::size_t index) {
	if (index >= _labels.size()) return *this;
	_selected = index;
	if (_onSelect) _onSelect(index);
	return *this;
}

std::string_view TabBar::className() const noexcept {
	return "TabBar";
}
