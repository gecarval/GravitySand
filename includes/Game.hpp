#ifndef GAME_HPP
#define GAME_HPP

// INCLUDES
#include "../classes/Gravity.hpp"
#include "Camera2D.hpp"
#include "RenderTexture.hpp"
#include "FlexBox.hpp"
#include "Focus.hpp"
#include <atomic>
#include <iostream>
#include <memory>
#include <omp.h>
#include <string>

struct Game {
	bool					drawQuads;
	raylib::Camera2D		camera;
	raylib::RenderTexture2D screen{::RenderTexture{}}; // zeroed: default ctor leaves id unset
	std::deque<Particle>	particles;
	QuadTree				quadTree;
	Gravity					gravity;
	bool					gravityOn;
	float					gravityValue;
	Focus					focus;
	std::unique_ptr<FlexBox> menu;
	void					updateParticlesVectors(void) {
		for (std::deque<Particle>::iterator p1 = this->particles.begin();
			 p1 != this->particles.cend(); p1++) {
			(*p1).update();
		}
	};
};

void initMenu(Game &game);
bool updateMenu(Game &game);
void renderMenu(const Game &game);
void engineInput(Game &game, bool mouseOverUI);

#endif
