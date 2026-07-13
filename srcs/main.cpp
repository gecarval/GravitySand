#include "../includes/Game.hpp"
#include <deque>

// Window Settings
static const char	*windowTitle = "Gravity Sand";
static const int	 windowWidth = 1200;
static const int	 windowHeight = 800;
static const int	 frameLimit = 120;
static const Vector2 drawFpsPos = (Vector2){10.0f, 10.0f};

// Game Camera2D Settings
static const float	 posX = windowWidth / 2.0f;
static const float	 posY = windowHeight / 2.0f;
static const Vector2 screenMiddle = (Vector2){posX, posY};
static const Vector2 target = screenMiddle;
static const Vector2 offset = screenMiddle;
static const float	 rotation = 0.0f;
static const float	 zoom = 1.0f;

// Render Texture Settings
static const Vector2 axisCenter = (Vector2){0.0f, 0.0f};
static const Color	 backGroundColor = (Color){0, 0, 24, 255};
static const Color	 screenColorTint = WHITE;

// Simulation Settings
static const int   initialParticleAmount = 30000;
static const float defaultGravityValue = 30.0f;

void initParticles(Game &game) {
	float	randYPos;
	float	randXPos;
	Vector2 pos;

	game.particles = std::deque<Particle>(initialParticleAmount);
	for (std::deque<Particle>::iterator p = game.particles.begin();
		 p != game.particles.cend(); p++) {
		randXPos = std::rand() % windowWidth;
		randYPos = std::rand() % windowHeight;
		pos = (Vector2){randXPos, randYPos};
		(*p).setPos(pos);
		(*p).setNewType(rand() % ParticleTypeLen);
		game.quadTree.setMin(pos);
		game.quadTree.setMax(pos);
	}
}

void initEngine(Game &game) {
	InitWindow(windowWidth, windowHeight, windowTitle);
	SetTargetFPS(frameLimit);
	rlImGuiSetup(true);
	initParticles(game);
	game.drawQuads = false;
	game.gravity.setGravity(defaultGravityValue);
	game.camera = (Camera2D){offset, target, rotation, zoom};
	game.screen = LoadRenderTexture(windowWidth, windowHeight);
}

void renderGame(Game &game) {
	static const Vector2 windowSize = (Vector2){windowWidth, windowHeight};
	BeginTextureMode(game.screen);
	ClearBackground(backGroundColor);
	for (std::deque<Particle>::iterator p = game.particles.begin();
		 p != game.particles.cend(); p++) {
		(*p).renderAt(game.camera, windowSize);
		game.quadTree.setMin((*p).getPos());
		game.quadTree.setMax((*p).getPos());
	}
	EndTextureMode();
	DrawTexture(game.screen.texture, axisCenter.x, axisCenter.y,
				screenColorTint);
	BeginMode2D(game.camera);
	if (game.drawQuads) {
		game.quadTree.renderQuads(game.camera);
	}
	EndMode2D();
	DrawFPS(drawFpsPos.x, drawFpsPos.y);
}

void updateEngine(Game &game) {
	engineInput(game);
	game.quadTree.build(game.particles);
	game.gravity.attract(game.quadTree);
	game.updateParticlesVectors();
	BeginDrawing();
	renderGame(game);
	renderImGui(game);
	EndDrawing();
	game.quadTree.clear();
}

void endEngine(Game &game) {
	game.quadTree.clear();
	game.particles.clear();
	UnloadTexture(game.screen.texture);
	rlImGuiShutdown();
	CloseWindow();
}

int main(void) {
	Game game;
	initEngine(game);
	while (!WindowShouldClose()) {
		updateEngine(game);
	}
	endEngine(game);
	return (0);
}
