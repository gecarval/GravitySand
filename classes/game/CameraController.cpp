#include "CameraController.hpp"

#include "Keymap.hpp"

#include <algorithm>
#include <cmath>

static raylib::Vector2 screenSize() {
	return raylib::Vector2(static_cast<float>(GetScreenWidth()),
						   static_cast<float>(GetScreenHeight()));
}

CameraController::CameraController()
	: _camera(), _screenSize(raylib::Vector2::Zero()) {
	_camera.SetZoom(1.0f);
}

CameraController &CameraController::update(bool mouseOverUI,
										   bool keyboardOverUI, bool wheelZoom) {
	const float dt = GetFrameTime();
	followScreenSize();
	if (!mouseOverUI) {
		panWithMouse();
		if (wheelZoom) zoomWithMouse();
	}
	if (!keyboardOverUI) {
		panWithKeyboard(dt);
		zoomWithKeyboard(dt);
	}
	return *this;
}

CameraController &CameraController::fitTo(raylib::Rectangle area) {
	const raylib::Vector2 screen = screenSize();
	const float			  zoom =
		std::min(screen.x / area.width, screen.y / area.height) * _fitMargin;
	_camera.SetOffset(screen * 0.5f);
	_camera.SetTarget(raylib::Vector2(area.x + area.width / 2,
									  area.y + area.height / 2));
	_camera.SetZoom(std::clamp(zoom, _minZoom, _maxZoom));
	_screenSize = screen;
	return *this;
}

CameraController &CameraController::followScreenSize() {
	const raylib::Vector2 screen = screenSize();
	if (screen == _screenSize) return *this;
	const raylib::Vector2 worldCenter =
		_camera.GetScreenToWorld(_screenSize * 0.5f);
	_camera.SetOffset(screen * 0.5f);
	_camera.SetTarget(worldCenter);
	_screenSize = screen;
	return *this;
}

CameraController &CameraController::begin() {
	_camera.BeginMode();
	return *this;
}

CameraController &CameraController::end() {
	_camera.EndMode();
	return *this;
}

raylib::Vector2 CameraController::toWorld(raylib::Vector2 screenPoint) const {
	return _camera.GetScreenToWorld(screenPoint);
}

raylib::Rectangle CameraController::getView() const {
	const raylib::Vector2 topLeft = toWorld(raylib::Vector2::Zero());
	const raylib::Vector2 size = screenSize() / _camera.GetZoom();
	return raylib::Rectangle(topLeft.x, topLeft.y, size.x, size.y);
}

float CameraController::getZoom() const noexcept {
	return _camera.zoom;
}

CameraController &CameraController::zoomAt(raylib::Vector2 screenPoint,
										   float		   factor) {
	const raylib::Vector2 worldPoint = _camera.GetScreenToWorld(screenPoint);
	_camera.SetOffset(screenPoint);
	_camera.SetTarget(worldPoint);
	_camera.SetZoom(std::clamp(_camera.GetZoom() * factor, _minZoom, _maxZoom));
	return *this;
}

CameraController &CameraController::panWithMouse() {
	const bool dragging = IsMouseButtonDown(MOUSE_BUTTON_RIGHT) ||
						  IsMouseButtonDown(MOUSE_BUTTON_MIDDLE);
	if (!dragging) return *this;
	const raylib::Vector2 delta = GetMouseDelta();
	_camera.SetTarget(raylib::Vector2(_camera.GetTarget()) -
					  delta / _camera.GetZoom());
	return *this;
}

// The mapped keys (WASD and Q/E by default) plus the arrows and +/-.
static bool mapped(const Keymap *keys, Keymap::Action action, int fallback) {
	return IsKeyDown(fallback) || (keys != nullptr && keys->down(action));
}

CameraController &CameraController::panWithKeyboard(float dt) {
	using A = Keymap::Action;
	raylib::Vector2 direction = raylib::Vector2::Zero();
	if (mapped(_keys, A::PanUp, KEY_UP)) direction.y -= 1.0f;
	if (mapped(_keys, A::PanDown, KEY_DOWN)) direction.y += 1.0f;
	if (mapped(_keys, A::PanLeft, KEY_LEFT)) direction.x -= 1.0f;
	if (mapped(_keys, A::PanRight, KEY_RIGHT)) direction.x += 1.0f;
	if (direction.LengthSqr() == 0.0f) return *this;

	const float distance = _keyPanSpeed * dt / _camera.GetZoom();
	_camera.SetTarget(raylib::Vector2(_camera.GetTarget()) +
					  direction.Normalize() * distance);
	return *this;
}

CameraController &CameraController::zoomWithMouse() {
	const float wheel = GetMouseWheelMove();
	if (wheel == 0.0f) return *this;
	return zoomAt(GetMousePosition(), std::pow(1.0f + _wheelZoomStep, wheel));
}

CameraController &CameraController::zoomWithKeyboard(float dt) {
	float direction = 0.0f;
	using A = Keymap::Action;
	if (mapped(_keys, A::ZoomIn, KEY_EQUAL) || IsKeyDown(KEY_KP_ADD))
		direction += 1.0f;
	if (mapped(_keys, A::ZoomOut, KEY_MINUS) || IsKeyDown(KEY_KP_SUBTRACT))
		direction -= 1.0f;
	if (direction == 0.0f) return *this;
	return zoomAt(screenSize() * 0.5f, std::pow(_keyZoomSpeed, direction * dt));
}

CameraController &CameraController::centreOn(raylib::Vector2 world) {
	_camera.SetOffset(screenSize() * 0.5f);
	_camera.SetTarget(world);
	return *this;
}

CameraController &CameraController::setKeymap(const Keymap *keys) noexcept {
	_keys = keys;
	return *this;
}

std::string_view CameraController::className() const noexcept {
	return "CameraController";
}
