#include "Dropdown.hpp"

#include <algorithm>
#include <cmath>

Dropdown::Dropdown(const std::string			  &label,
				   const std::vector<std::string> &options,
				   const Getter &getSelected, const Setter &onSelect,
				   raylib::Vector2 size)
	: UI(raylib::Rectangle(0, 0, size.x, size.y)), _label(label),
	  _options(options), _getSelected(getSelected), _onSelect(onSelect),
	  _open(false), _hovered(false), _hoveredOption(_none), _firstVisible(0) {
}

raylib::Rectangle Dropdown::box() const noexcept {
	return raylib::Rectangle(_bounds.x, _bounds.y + _labelHeight, _bounds.width,
							 _bounds.height - _labelHeight);
}

// Opens on the side with room; when neither side fits, the list scrolls.
raylib::Rectangle Dropdown::listBounds() const noexcept {
	const raylib::Rectangle header = box();
	const raylib::Rectangle view = getViewport();
	const float full = _optionHeight * static_cast<float>(_options.size());
	const float below = header.y + header.height;
	const float spaceBelow = view.y + view.height - below;
	const float spaceAbove = header.y - view.y;
	const bool	openBelow = full <= spaceBelow || spaceBelow >= spaceAbove;
	const float space = openBelow ? spaceBelow : spaceAbove;
	const float fitting = std::floor(space / _optionHeight) * _optionHeight;
	const float height = std::clamp(fitting, _optionHeight, full);
	return raylib::Rectangle(header.x, openBelow ? below : header.y - height,
							 header.width, height);
}

std::size_t Dropdown::visibleCount() const noexcept {
	return static_cast<std::size_t>(
		std::lround(listBounds().height / _optionHeight));
}

raylib::Rectangle Dropdown::optionBounds(std::size_t index) const noexcept {
	const raylib::Rectangle list = listBounds();
	const float				row = static_cast<float>(index - _firstVisible);
	return raylib::Rectangle(list.x, list.y + _optionHeight * row, list.width,
							 _optionHeight);
}

std::size_t Dropdown::optionAt(raylib::Vector2 point) const noexcept {
	const raylib::Rectangle list = listBounds();
	if (!CheckCollisionPointRec(point, list)) return _none;
	const std::size_t index =
		_firstVisible +
		static_cast<std::size_t>((point.y - list.y) / _optionHeight);
	return index < _options.size() ? index : _none;
}

Dropdown &Dropdown::scrollTo(std::size_t first) noexcept {
	const std::size_t visible = visibleCount();
	const std::size_t last =
		_options.size() > visible ? _options.size() - visible : 0;
	_firstVisible = std::min(first, last);
	return *this;
}

Dropdown &Dropdown::scrollWithWheel(raylib::Vector2 mouse) noexcept {
	const float wheel = GetMouseWheelMove();
	if (wheel == 0.0f || !CheckCollisionPointRec(mouse, listBounds()))
		return *this;
	const long first = static_cast<long>(_firstVisible) -
					   static_cast<long>(std::lround(wheel));
	return scrollTo(static_cast<std::size_t>(std::max(first, 0L)));
}

std::size_t Dropdown::getSelected() const {
	return _getSelected ? _getSelected() : 0;
}

bool Dropdown::update(raylib::Vector2 mouse, Focus &focus) {
	if (!_visible) return false;
	_hovered =
		CheckCollisionPointRec(mouse, box()) && focus.isMouseFreeFor(*this);
	if (_open) scrollWithWheel(mouse);
	_hoveredOption = _open ? optionAt(mouse) : _none;

	if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && (_open || _hovered))
		focus.captureMouse(*this);
	if (focus.hasMouse(*this) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT))
		handleRelease(focus);
	return _open || _hovered || focus.hasMouse(*this);
}

Dropdown &Dropdown::handleRelease(Focus &focus) {
	if (_hoveredOption != _none) {
		if (_onSelect) _onSelect(_hoveredOption);
		_open = false;
	} else {
		_open = _hovered && !_open;
		if (_open) scrollTo(getSelected());
	}
	if (!_open) focus.releaseMouse(*this);
	return *this;
}

const Dropdown &Dropdown::drawText(const std::string	   &text,
								   const raylib::Rectangle &area) const {
	const int textY = static_cast<int>(area.y + (area.height - _fontSize) / 2);
	::DrawText(text.c_str(), static_cast<int>(area.x + 8.0f), textY, _fontSize,
			   _textColor);
	return *this;
}

void Dropdown::draw() const {
	if (!_visible) return;
	::DrawText(_label.c_str(), static_cast<int>(_bounds.x),
			   static_cast<int>(_bounds.y), _fontSize, _textColor);

	const raylib::Rectangle header = box();
	DrawRectangleRec(header, _hovered || _open ? _hoverColor : _idleColor);
	DrawRectangleLinesEx(header, 1.0f, _borderColor);
	const std::size_t selected = getSelected();
	if (selected < _options.size()) drawText(_options[selected], header);

	const char *arrow = _open ? "^" : "v";
	const int	arrowX = static_cast<int>(header.x + header.width) -
						 MeasureText(arrow, _fontSize) - 8;
	::DrawText(arrow, arrowX,
			   static_cast<int>(header.y + (header.height - _fontSize) / 2),
			   _fontSize, _textColor);
}

void Dropdown::drawOverlay() const {
	if (!_visible || !_open) return;
	const std::size_t selected = getSelected();
	const std::size_t end =
		std::min(_options.size(), _firstVisible + visibleCount());
	DrawRectangleRec(listBounds(), _panelColor);
	for (std::size_t i = _firstVisible; i < end; ++i) {
		const raylib::Rectangle option = optionBounds(i);
		if (i == _hoveredOption)
			DrawRectangleRec(option, _hoverColor);
		else if (i == selected)
			DrawRectangleRec(option, _activeColor);
		drawText(_options[i], option);
	}
	drawScrollBar();
	DrawRectangleLinesEx(listBounds(), 1.0f, _borderColor);
}

const Dropdown &Dropdown::drawScrollBar() const {
	const std::size_t visible = visibleCount();
	if (visible >= _options.size()) return *this;
	const raylib::Rectangle list = listBounds();
	const float				total = static_cast<float>(_options.size());
	const float				thumbY =
		list.y + list.height * static_cast<float>(_firstVisible) / total;
	const float thumbHeight = list.height * static_cast<float>(visible) / total;
	DrawRectangleRec(raylib::Rectangle(list.x + list.width - _scrollBarWidth,
									   thumbY, _scrollBarWidth, thumbHeight),
					 _activeColor);
	return *this;
}

std::string_view Dropdown::className() const noexcept {
	return "Dropdown";
}
