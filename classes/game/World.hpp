#ifndef WORLD_HPP
#define WORLD_HPP

#include "../Gravity.hpp"
#include "Object.hpp"
#include "Random.hpp"
#include "Rectangle.hpp"
#include "Settings.hpp"

#include <cstddef>
#include <string_view>
#include <vector>

// The world shell: its mode, edges, seed and presets are final; the particles
// inside are still the old n-body ones until M1 replaces them with the grid.
class World : public Object {
  private:
	Settings::World		  _config;
	Random				  _random;
	std::vector<Particle> _particles;
	QuadTree			  _tree;
	Gravity				  _gravity;

	static constexpr float _infiniteStartWidth = 640.0f;
	static constexpr float _infiniteStartHeight = 360.0f;
	static constexpr float _planetRadius = 0.35f;
	static constexpr float _groundDepth = 0.25f;

	World			 &spawnPreset();
	World			 &spawn(raylib::Vector2 position);
	World			 &applyGravity(const Settings::Gravity &gravity);
	World			 &rebuildTree();
	World			 &applyEdges();
	World			 &despawnFar();
	World			 &removeAt(std::size_t index);
	bool			  keepInside(Particle &particle) const;
	raylib::Rectangle treeBounds() const;
	raylib::Vector2	  centreOfMass() const;

  public:
	explicit World(const Settings::World &config);
	World(World &&other) = delete;
	World(const World &other) = delete;
	World &operator=(World &&other) = delete;
	World &operator=(const World &other) = delete;
	~World() noexcept override;

	World		&step(float dt, const Settings::Gravity &gravity,
					  bool wantTree);
	const World &draw(const Settings::Render &render, raylib::Rectangle view,
					  float zoom) const;

	const Settings::World &getConfig() const noexcept;
	bool				   isFixed() const noexcept;
	bool				   contains(raylib::Vector2 position) const noexcept;
	raylib::Rectangle	   getStartArea() const noexcept;
	std::size_t			   getParticleCount() const noexcept;

	std::string_view className() const noexcept override;
};

#endif // WORLD_HPP
