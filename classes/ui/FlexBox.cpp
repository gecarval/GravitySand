#include "FlexBox.hpp"

#include "rlgl.h"

#include <algorithm>

FlexBox::FlexBox(const std::string &title, raylib::Vector2 position,
				 Direction direction, float padding, float gap)
	: UI(raylib::Rectangle(position.x, position.y, 0, 0)), _title(title),
	  _direction(direction), _padding(padding), _gap(gap),
	  _dragOffset(raylib::Vector2::Zero()), _scale(1.0f), _resizing(false),
	  _gripHovered(false) {
	layout();
}

bool FlexBox::hasTitle() const noexcept {
	return !_title.empty();
}

float FlexBox::titleHeight() const noexcept {
	return hasTitle() ? _titleHeight : 0.0f;
}

raylib::Rectangle FlexBox::titleBar() const noexcept {
	return raylib::Rectangle(_bounds.x, _bounds.y, _bounds.width,
							 titleHeight());
}

raylib::Rectangle FlexBox::resizeGrip() const noexcept {
	return raylib::Rectangle(_bounds.x + _bounds.width - _gripSize,
							 _bounds.y + _bounds.height - _gripSize, _gripSize,
							 _gripSize);
}

// The box is drawn scaled around its top-left corner, so the mouse is
// mapped back into unscaled coordinates before the children see it.
raylib::Vector2 FlexBox::toLocal(raylib::Vector2 screen) const noexcept {
	const raylib::Vector2 origin = getPosition();
	return origin + (screen - origin) / _scale;
}

raylib::Rectangle FlexBox::childViewport() const noexcept {
	const raylib::Rectangle view = getViewport();
	const raylib::Vector2	origin = toLocal(raylib::Vector2(view.x, view.y));
	return raylib::Rectangle(origin.x, origin.y, view.width / _scale,
							 view.height / _scale);
}

void FlexBox::beginScale() const {
	if (_scale == 1.0f) return;
	rlPushMatrix();
	rlTranslatef(_bounds.x, _bounds.y, 0.0f);
	rlScalef(_scale, _scale, 1.0f);
	rlTranslatef(-_bounds.x, -_bounds.y, 0.0f);
}

void FlexBox::endScale() const {
	if (_scale != 1.0f) rlPopMatrix();
}

FlexBox &FlexBox::layout() {
	const float startX = _bounds.x + _padding;
	const float startY = _bounds.y + titleHeight() + _padding;
	float		cursorX = startX;
	float		cursorY = startY;
	float		contentWidth = MeasureText(_title.c_str(), _fontSize) + 0.0f;
	float		contentHeight = 0.0f;
	bool		first = true;

	// Size is read after moving: a nested box lays itself out when moved.
	for (const std::unique_ptr<UI> &child : _children) {
		if (!child->isVisible()) continue;
		if (_direction == Direction::Column) {
			if (!first) cursorY += _gap;
			child->setPosition(raylib::Vector2(startX, cursorY));
			const raylib::Vector2 size = child->getSize();
			cursorY += size.y;
			contentWidth = std::max(contentWidth, size.x);
			contentHeight = cursorY - startY;
		} else {
			if (!first) cursorX += _gap;
			child->setPosition(raylib::Vector2(cursorX, startY));
			const raylib::Vector2 size = child->getSize();
			cursorX += size.x;
			contentWidth = std::max(contentWidth, cursorX - startX);
			contentHeight = std::max(contentHeight, size.y);
		}
		first = false;
	}
	setSize(raylib::Vector2(contentWidth + 2 * _padding,
							titleHeight() + contentHeight + 2 * _padding));
	return *this;
}

FlexBox &FlexBox::add(std::unique_ptr<UI> child) {
	if (child) _children.push_back(std::move(child));
	return layout();
}

bool FlexBox::update(raylib::Vector2 mouse, Focus &focus) {
	const raylib::Vector2 local = toLocal(mouse);
	updateGripHover(local, focus);
	if (!_visible) return false;
	keepOnScreen();
	if (focus.hasMouse(*this)) return dragTo(mouse, focus);
	if (startedDragging(mouse, focus)) return true;

	const raylib::Rectangle view = childViewport();
	bool					captured = false;
	for (const std::unique_ptr<UI> &child : _children) {
		child->setViewport(view);
		if (child->update(local, focus)) captured = true;
	}
	return captured || contains(local);
}

// The grip lights up and shows a resize cursor so it reads as draggable.
void FlexBox::updateGripHover(raylib::Vector2 local, Focus &focus) {
	bool hovered = false;
	if (_visible && hasTitle())
		hovered = focus.hasMouse(*this)
					  ? _resizing
					  : focus.isMouseFreeFor(*this) &&
							CheckCollisionPointRec(local, resizeGrip());
	if (hovered != _gripHovered)
		SetMouseCursor(hovered ? MOUSE_CURSOR_RESIZE_NWSE
							   : MOUSE_CURSOR_DEFAULT);
	_gripHovered = hovered;
}

bool FlexBox::startedDragging(raylib::Vector2 mouse, Focus &focus) {
	if (!hasTitle() || !IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) return false;
	const raylib::Vector2 local = toLocal(mouse);
	const bool			  onGrip = CheckCollisionPointRec(local, resizeGrip());
	const bool			  onTitle = CheckCollisionPointRec(local, titleBar());
	if (!(onGrip || onTitle) || !focus.captureMouse(*this)) return false;
	_resizing = onGrip;
	_dragOffset = mouse - getPosition();
	return true;
}

bool FlexBox::dragTo(raylib::Vector2 mouse, Focus &focus) {
	if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
		focus.releaseMouse(*this);
		return false;
	}
	if (!_resizing) {
		setPosition(mouse - _dragOffset);
		keepOnScreen();
		return true;
	}
	// Keep the grip under the mouse: the scale is how far it was pulled.
	const raylib::Vector2 pulled = mouse - getPosition();
	setScale(
		std::min(std::max(pulled.x / _bounds.width, pulled.y / _bounds.height),
				 fittingScale()));
	return true;
}

// The largest scale that still keeps the box inside the screen margin.
float FlexBox::fittingScale() const noexcept {
	const raylib::Rectangle view = getViewport();
	const float				right = view.x + view.width - _screenMargin;
	const float				bottom = view.y + view.height - _screenMargin;
	return std::min((right - _bounds.x) / _bounds.width,
					(bottom - _bounds.y) / _bounds.height);
}

// A titled box is a window: it never leaves the screen, even after the
// window shrinks or a taller page is shown.
void FlexBox::keepOnScreen() {
	if (!hasTitle()) return;
	const raylib::Rectangle view = getViewport();
	const float				room = 2.0f * _screenMargin;
	const float largest = std::min((view.width - room) / _bounds.width,
								   (view.height - room) / _bounds.height);
	if (_scale > largest) setScale(largest);
	const raylib::Vector2 size = getSize() * _scale;
	const float			  maxX = view.x + view.width - size.x - _screenMargin;
	const float			  maxY = view.y + view.height - size.y - _screenMargin;
	const raylib::Vector2 position(
		std::max(view.x + _screenMargin, std::min(_bounds.x, maxX)),
		std::max(view.y + _screenMargin, std::min(_bounds.y, maxY)));
	if (position.x != _bounds.x || position.y != _bounds.y)
		setPosition(position);
}

void FlexBox::draw() const {
	if (!_visible) return;
	beginScale();
	if (hasTitle()) drawFrame();
	for (const std::unique_ptr<UI> &child : _children) child->draw();
	if (hasTitle()) drawGrip();
	endScale();
}

void FlexBox::drawOverlay() const {
	if (!_visible) return;
	beginScale();
	for (const std::unique_ptr<UI> &child : _children) child->drawOverlay();
	endScale();
}

void FlexBox::drawFrame() const {
	const raylib::Rectangle bar = titleBar();
	DrawRectangleRec(_bounds, _panelColor);
	DrawRectangleRec(bar, _titleColor);
	DrawRectangleLinesEx(_bounds, 1.0f, _borderColor);
	const int textY = static_cast<int>(bar.y + (bar.height - _fontSize) / 2);
	DrawText(_title.c_str(), static_cast<int>(bar.x + _padding), textY,
			 _fontSize, _textColor);
}

void FlexBox::drawGrip() const {
	const raylib::Rectangle grip = resizeGrip();
	const raylib::Vector2	corner(grip.x + grip.width, grip.y + grip.height);
	DrawTriangle(raylib::Vector2(corner.x, grip.y),
				 raylib::Vector2(grip.x, corner.y), corner,
				 _gripHovered ? _activeColor : _borderColor);
}

FlexBox &FlexBox::setPosition(raylib::Vector2 position) {
	UI::setPosition(position);
	layout();
	return *this;
}

FlexBox &FlexBox::setScale(float scale) noexcept {
	_scale = std::clamp(scale, _minScale, _maxScale);
	return *this;
}

float FlexBox::getScale() const noexcept {
	return _scale;
}

std::string_view FlexBox::className() const noexcept {
	return "FlexBox";
}
