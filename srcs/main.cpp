#include "../includes/Game.hpp"
#include "Window.hpp"
#include <cstdlib>
#include <deque>

// Window Settings
constexpr char			  windowTitle[] = "Gravity Sand";
constexpr int			  windowWidth = 1200;
constexpr int			  windowHeight = 800;
constexpr int			  frameLimit = 120;
constexpr raylib::Vector2 drawFpsPos = raylib::Vector2(10.0f, 10.0f);

// Game Camera2D Settings
constexpr float			  posX = windowWidth / 2.0f;
constexpr float			  posY = windowHeight / 2.0f;
constexpr raylib::Vector2 screenMiddle = raylib::Vector2(posX, posY);
constexpr raylib::Vector2 target = screenMiddle;
constexpr raylib::Vector2 offset = screenMiddle;
constexpr float			  rotation = 0.0f;
constexpr float			  zoom = 1.0f;

// Render Texture Settings
constexpr raylib::Vector2 axisCenter = raylib::Vector2(0.0f, 0.0f);
constexpr raylib::Color	  backGroundColor = raylib::Color(0, 0, 24, 255);
constexpr raylib::Color	  screenColorTint = WHITE;

// Simulation Settings
constexpr int	initialParticleAmount = 30000;
constexpr float defaultGravityValue = 30.0f;

void initParticles(Game &game) {
	game.particles = std::deque<Particle>(initialParticleAmount);
	for (Particle &p : game.particles) {
		const raylib::Vector2 pos(std::rand() % windowWidth,
								  std::rand() % windowHeight);
		p.setPos(pos);
		p.setNewType(std::rand() % ParticleTypeLen);
		game.quadTree.setMin(pos);
		game.quadTree.setMax(pos);
	}
}

void initEngine(Game &game) {
	initParticles(game);
	game.gravityValue = defaultGravityValue;
	game.camera = raylib::Camera2D(offset, target, rotation, zoom);
	game.screen = raylib::RenderTexture2D(windowWidth, windowHeight);
	initMenu(game);
}

void renderGame(Game &game) {
	constexpr raylib::Vector2 windowSize(windowWidth, windowHeight);
	game.screen.BeginMode();
	ClearBackground(backGroundColor);
	for (const Particle &p : game.particles) {
		p.renderAt(game.camera, windowSize);
		game.quadTree.setMin(p.getPos());
		game.quadTree.setMax(p.getPos());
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
