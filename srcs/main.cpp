#include "../includes/Game.hpp"
#include "Window.hpp"
#include <deque>

// Window Settings
static const char	*windowTitle = "Gravity Sand";
static const int	 windowWidth = 1200;
static const int	 windowHeight = 800;
static const int	 frameLimit = 120;
static const raylib::Vector2 drawFpsPos = raylib::Vector2(10.0f, 10.0f);

// Game Camera2D Settings
static const float	 posX = windowWidth / 2.0f;
static const float	 posY = windowHeight / 2.0f;
static const raylib::Vector2 screenMiddle = raylib::Vector2(posX, posY);
static const raylib::Vector2 target = screenMiddle;
static const raylib::Vector2 offset = screenMiddle;
static const float	 rotation = 0.0f;
static const float	 zoom = 1.0f;

// Render Texture Settings
static const raylib::Vector2 axisCenter = raylib::Vector2(0.0f, 0.0f);
static const raylib::Color backGroundColor = raylib::Color(0, 0, 24, 255);
static const raylib::Color screenColorTint = WHITE;

// Simulation Settings
static const int   initialParticleAmount = 30000;
static const float defaultGravityValue = 30.0f;

void initParticles(Game &game) {
	float	randYPos;
	float	randXPos;
	raylib::Vector2 pos;

	game.particles = std::deque<Particle>(initialParticleAmount);
	for (std::deque<Particle>::iterator p = game.particles.begin();
		 p != game.particles.cend(); p++) {
		randXPos = std::rand() % windowWidth;
		randYPos = std::rand() % windowHeight;
		pos = raylib::Vector2(randXPos, randYPos);
		(*p).setPos(pos);
		(*p).setNewType(rand() % ParticleTypeLen);
		game.quadTree.setMin(pos);
		game.quadTree.setMax(pos);
	}
}

void initEngine(Game &game) {
	initParticles(game);
	game.drawQuads = false;
	game.gravityOn = false;
	game.gravityValue = defaultGravityValue;
	game.camera = raylib::Camera2D(offset, target, rotation, zoom);
	game.screen = raylib::RenderTexture2D(windowWidth, windowHeight);
	initMenu(game);
}

void renderGame(Game &game) {
	static const raylib::Vector2 windowSize = raylib::Vector2(windowWidth, windowHeight);
	game.screen.BeginMode();
	ClearBackground(backGroundColor);
	for (std::deque<Particle>::iterator p = game.particles.begin();
		 p != game.particles.cend(); p++) {
		(*p).renderAt(game.camera, windowSize);
		game.quadTree.setMin((*p).getPos());
		game.quadTree.setMax((*p).getPos());
	}
	game.screen.EndMode();
	DrawTexture(game.screen.texture, axisCenter.x, axisCenter.y,
				screenColorTint);
	game.camera.BeginMode();
	if (game.drawQuads) {
		game.quadTree.renderQuads(game.camera);
	}
	game.camera.EndMode();
	DrawFPS(drawFpsPos.x, drawFpsPos.y);
}

void updateEngine(Game &game) {
	const bool mouseOverUI = updateMenu(game);
	engineInput(game, mouseOverUI);
	game.quadTree.build(game.particles);
	game.gravity.attract(game.quadTree);
	game.updateParticlesVectors();
	BeginDrawing();
	renderGame(game);
	renderMenu(game);
	EndDrawing();
	game.quadTree.clear();
}

void endEngine(Game &game) {
	game.quadTree.clear();
	game.particles.clear();
}

int main(void) {
	// Declared before Game so the window outlives the GPU resources in it.
	raylib::Window window(windowWidth, windowHeight, windowTitle);
	window.SetTargetFPS(frameLimit);
	Game game;
	initEngine(game);
	while (!window.ShouldClose()) {
		updateEngine(game);
	}
	endEngine(game);
	return (0);
}
