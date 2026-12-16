#ifndef GAME_HPP
#define GAME_HPP

// INCLUDES
#include "../classes/Gravity.hpp"
#include "Camera2D.hpp"
#include "RenderTexture.hpp"
#include "imgui/imgui.h"
#include "imgui/rlImGui.h"
#include <atomic>
#include <iostream>
#include <omp.h>
#include <string>

struct Game {
	bool					drawQuads;
	raylib::Camera2D		camera;
	raylib::RenderTexture2D screen{::RenderTexture{}}; // zeroed: default ctor leaves id unset
	std::deque<Particle>	particles;
	QuadTree				quadTree;
	Gravity					gravity;
	void					updateParticlesVectors(void) {
		for (std::deque<Particle>::iterator p1 = this->particles.begin();
			 p1 != this->particles.cend(); p1++) {
			(*p1).update();
		}
	};
};

void renderImGui(Game &game);
void engineInput(Game &game);

#endif
