#ifndef GAME_HPP
#define GAME_HPP

// INCLUDES
#include "../classes/Gravity.hpp"
#include "Camera2D.hpp"
#include "FlexBox.hpp"
#include "Focus.hpp"
#include "RenderTexture.hpp"
#include <atomic>
#include <iostream>
#include <memory>
#include <omp.h>
#include <string>

struct Game {
	bool			 drawQuads = false;
	raylib::Camera2D camera;
	// Zeroed: raylib-cpp's default ctor leaves the id unset.
	raylib::RenderTexture2D	 screen{::RenderTexture{}};
	std::deque<Particle>	 particles;
	QuadTree				 quadTree;
	Gravity					 gravity;
	bool					 gravityOn = false;
	float					 gravityValue = 0.0f;
	Focus					 focus;
	std::unique_ptr<FlexBox> menu;
	void					 updateParticlesVectors(void) {
		for (Particle &p : this->particles) p.update();
	};
};

void initMenu(Game &game);
bool updateMenu(Game &game);
void renderMenu(const Game &game);
void engineInput(Game &game, bool mouseOverUI);

#endif
