#ifndef SUBSTANCE_HPP
#define SUBSTANCE_HPP

#include "Color.hpp"
#include "Object.hpp"
#include "Particle.hpp"
#include "Random.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

class World;

// The eight neighbour directions, clockwise from +x. With y pointing down,
// index 2 is "down" on screen.
struct Direction {
	int x;
	int y;
};

inline constexpr std::array<Direction, 8> directions = {{
	{1, 0},
	{1, 1},
	{0, 1},
	{-1, 1},
	{-1, 0},
	{-1, -1},
	{0, -1},
	{1, -1},
}};

constexpr Direction directionAt(int index) noexcept {
	return directions[static_cast<std::size_t>(((index % 8) + 8) % 8)];
}

struct StepContext {
	float dt;
	float gravityX;
	float gravityY;
	float gravity;
	float upX;
	float upY;
	int	  down;
	bool  hasDown;
	int	  maxCells;
	float airResistance;
	bool  atmosphere;
	float ground;
	float height;
	float airDensity;
	float scaleHeight;
	float stiffness;
	float bandThickness;
	// The particle's neighbour force (M10, Forces model), added to its
	// acceleration as is (not scaled by gravityScale).
	float forceX;
	float forceY;
	// M11: the velocity was already integrated by the pressure solve, so
	// travel adds no acceleration (gravity, forces) this tick.
	bool  integrated;
	// M12: gases move by buoyancy and a thermal kick (Forces model).
	bool  forces;
	float thermalKick;
};

class Substance : public Object {
  public:
	enum class Kind { Solid, Liquid, Gas };

	struct Properties {
		std::string	  name;
		Kind		  kind = Kind::Solid;
		raylib::Color color = WHITE;
		raylib::Color colorEnd = WHITE;
		float		  shade = 0.08f;
		float		  density = 1.0f;
		float		  gravityScale = 1.0f;
		float		  drag = 0.0f;
		float		  restitution = 0.0f;
		float		  friction = 0.1f;
		int			  fluidity = 0;
		float		  drift = 0.0f;
		bool		  rigid = false;
		float		  lifeMin = -1.0f;
		float		  lifeMax = -1.0f;
		float		  temperature = 20.0f;
		bool		  band = true;
		float		  height = -1.0f;
		float		  conductivity = 0.2f;
		float		  heatCapacity = 1.0f;
		bool		  heatSource = false;
		// Neighbour forces (M10, "Fluid model: Forces"): push below one
		// cell, a weak pull of `cohesion` out to `range` cells.
		float		  repulsion = 0.0f;
		float		  cohesion = 0.0f;
		float		  range = 2.0f;
		// M11: the share of the velocity gap to the liquid neighbours' mean
		// closed each tick (0..1).
		float		  viscosity = 0.0f;
	};

  protected:
	Properties _properties;

	bool spread(World &world, std::size_t index, const StepContext &context,
				int down, int distance) const;
	bool slideDiagonally(World &world, std::size_t index,
						 const StepContext &context, int down) const;
	bool driftSideways(World &world, std::size_t index,
					   const StepContext &context, int down) const;
	bool fallWithGravity(World &world, std::size_t index,
						 const StepContext &context) const;
	int	 fallDirection(const StepContext &context) const noexcept;

  public:
	explicit Substance(const Properties &properties);
	Substance(Substance &&other) noexcept = default;
	Substance(const Substance &other) = default;
	Substance &operator=(Substance &&other) noexcept = default;
	Substance &operator=(const Substance &other) = default;
	~Substance() noexcept override = default;

	virtual void step(World &world, std::size_t index,
					  const StepContext &context) const = 0;
	virtual raylib::Color colorOf(const Particle &particle) const;

	const Properties &getProperties() const noexcept;
	Properties		 &editProperties() noexcept;
	const std::string &getName() const noexcept;
	Kind			  getKind() const noexcept;
	float			  spawnLife(Random &random) const noexcept;
	bool			  hasLifetime() const noexcept;

	std::string_view className() const noexcept override;
};

class Solid : public Substance {
  public:
	explicit Solid(const Properties &properties);

	void step(World &world, std::size_t index,
			  const StepContext &context) const override;

	std::string_view className() const noexcept override;
};

class Liquid : public Substance {
  private:
	static constexpr int _levelReach = 64;

	bool flowSideways(World &world, std::size_t index, int down) const;
	bool followVelocity(World &world, std::size_t index,
						const StepContext &context) const;

  public:
	explicit Liquid(const Properties &properties);

	void step(World &world, std::size_t index,
			  const StepContext &context) const override;

	std::string_view className() const noexcept override;
};

class Gas : public Substance {
  private:
	void  stepOnForces(World &world, std::size_t index,
					   const StepContext &context) const;
	static constexpr float _maxBuoyancy = 3.0f;
	static constexpr float _mixChance = 0.1f;
	static constexpr float _kickGravity = 50.0f;
	float bandHeight(const StepContext &context,
					 const Particle	   &particle) const noexcept;

  public:
	explicit Gas(const Properties &properties);

	void		  step(World &world, std::size_t index,
					   const StepContext &context) const override;
	raylib::Color colorOf(const Particle &particle) const override;

	static float bandCentre(const Properties &properties, float airDensity,
							float scaleHeight) noexcept;

	std::string_view className() const noexcept override;
};

#endif // SUBSTANCE_HPP
