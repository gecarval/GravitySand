#include "../includes/Game.hpp"
#include "Button.hpp"
#include "Checkbox.hpp"
#include "Slider.hpp"

static const raylib::Vector2 menuPosition = raylib::Vector2(10.0f, 40.0f);
static const float			 MAX_G = 10000.0f;
static const float			 gravityStep = 1.0f;

// Gravity is only applied while the switch is on; the slider value is kept
// so turning it back on restores it.
static void applyGravity(Game &game) {
	game.gravity.setGravity(game.gravityOn ? game.gravityValue : 0.0f);
}

void initMenu(Game &game) {
	game.menu = std::make_unique<FlexBox>("Gravity Sand Settings", menuPosition);
	FlexBox &menu = *game.menu;
	menu.add<Checkbox>(
		"Gravity", [&game] { return game.gravityOn; },
		[&game](bool value) {
			game.gravityOn = value;
			applyGravity(game);
		});
	menu.add<Checkbox>(
		"Draw quads", [&game] { return game.drawQuads; },
		[&game](bool value) { game.drawQuads = value; });
	menu.add<Slider>(
		"Gravity value (G)", -MAX_G, MAX_G, gravityStep,
		[&game] { return game.gravityValue; },
		[&game](float value) {
			game.gravityValue = value;
			applyGravity(game);
		});
	menu.add<Button>("Funny button",
					 [] { std::cout << "LMAO!" << std::endl; });
	applyGravity(game);
}

// Returns true when the menu used the mouse this frame.
bool updateMenu(Game &game) {
	return game.menu->update(GetMousePosition(), game.focus);
}

void renderMenu(const Game &game) {
	game.menu->draw();
	game.menu->drawOverlay();
}
