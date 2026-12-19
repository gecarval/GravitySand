#ifndef CAMERACONTROLLER_HPP
#define CAMERACONTROLLER_HPP

#include "Camera2D.hpp"
#include "Object.hpp"
#include "Rectangle.hpp"
#include "Vector2.hpp"

#include <string_view>

class Keymap;

class CameraController : public Object {
  private:
	raylib::Camera2D _camera;
	raylib::Vector2	 _screenSize;
	const Keymap	*_keys = nullptr;

	static constexpr float _minZoom = 0.05f;
	static constexpr float _maxZoom = 40.0f;
	static constexpr float _wheelZoomStep = 0.1f;
	static constexpr float _keyZoomSpeed = 1.5f;
	static constexpr float _keyPanSpeed = 600.0f;
	static constexpr float _fitMargin = 0.95f;

	CameraController &followScreenSize();
	CameraController &zoomAt(raylib::Vector2 screenPoint, float factor);
	CameraController &panWithMouse();
	CameraController &panWithKeyboard(float dt);
	CameraController &zoomWithMouse();
	CameraController &zoomWithKeyboard(float dt);

  public:
	CameraController();
	CameraController(CameraController &&other) noexcept = default;
	CameraController(const CameraController &other) = default;
	CameraController &operator=(CameraController &&other) noexcept = default;
	CameraController &operator=(const CameraController &other) = default;
	~CameraController() noexcept override = default;

	CameraController &update(bool mouseOverUI, bool keyboardOverUI,
							 bool wheelZoom);
	CameraController &fitTo(raylib::Rectangle area);
	CameraController &centreOn(raylib::Vector2 world);
	CameraController &setKeymap(const Keymap *keys) noexcept;
	CameraController &begin();
	CameraController &end();

	raylib::Vector2	  toWorld(raylib::Vector2 screenPoint) const;
	raylib::Rectangle getView() const;
	float			  getZoom() const noexcept;

	std::string_view className() const noexcept override;
};

#endif // CAMERACONTROLLER_HPP
