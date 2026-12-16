#include "../includes/Game.hpp"

// mouseOverUI: the menu used the mouse this frame, so the camera ignores it.
void engineInput(Game &game, bool mouseOverUI) {
	const float			  walkSpeed = 20.0f / game.camera.zoom;
	const raylib::Vector2 mousePan =
		raylib::Vector2(GetMouseDelta()) / game.camera.zoom;
	static const float minZoom = 0.1f;
	static const float maxZoom = 3.0f;

	if (!mouseOverUI) {
		if (IsMouseButtonDown(MOUSE_RIGHT_BUTTON)) {
			game.camera.target = raylib::Vector2(game.camera.target) - mousePan;
		}
		game.camera.zoom += GetMouseWheelMove() * game.camera.zoom * 0.1f;
		game.camera.zoom = Clamp(game.camera.zoom, minZoom, maxZoom);
	}
	// While a slider value is being typed the keys belong to the UI.
	if (game.focus.isKeyboardCaptured()) return;
	if (IsKeyDown(KEY_W)) {
		game.camera.target.y -= walkSpeed;
	}
	if (IsKeyDown(KEY_S)) {
		game.camera.target.y += walkSpeed;
	}
	if (IsKeyDown(KEY_A)) {
		game.camera.target.x -= walkSpeed;
	}
	if (IsKeyDown(KEY_D)) {
		game.camera.target.x += walkSpeed;
	}
}
