#ifndef WORLD_HPP
#define WORLD_HPP

#include "Chunk.hpp"
#include "Substance.hpp"
#include "MaterialRegistry.hpp"
#include "Object.hpp"
#include "Particle.hpp"
#include "Random.hpp"
#include "Rectangle.hpp"
#include "Settings.hpp"
#include "Vector2.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

// A grid of chunks holding one particle per cell. Fixed worlds create all
// their chunks up front and apply edge rules; Infinite worlds create chunks
// as particles reach them and free them once they've been empty a while.
class World : public Object {
  public:
	enum class Cell { Free, Occupied, Blocked, Void };
	enum class Move { Moved, Blocked, Removed };
	enum class Spawn { Spawned, Occupied, Outside, PoolFull, ChunkLimit };

  private:
	struct Target {
		Cell		 cell;
		std::int32_t x;
		std::int32_t y;
	};

	Settings::World										_config;
	const MaterialRegistry							   &_materials;
	Random												_random;
	std::vector<Particle>								_particles;
	std::size_t											_capacity;
	std::unordered_map<std::uint64_t, std::unique_ptr<Chunk>> _chunks;
	mutable Chunk									   *_cache;
	int													_shift;
	int													_size;
	std::int32_t										_mask;
	std::uint8_t										_parity;
	bool												_chunkLimitHit;
	std::size_t											_awakeChunks;
	std::size_t											_stepped;
	bool												_sleepEnabled;
	std::uint8_t										_sleepTicks;
	std::size_t											_renderMode;
	bool												_hasDown;
	float												_downX;
	float												_downY;
	float												_ground;

	static constexpr int   _wakeTicks = 3;
	static constexpr int   _freeAfterTicks = 600;
	static constexpr float _restSpeed = 0.01f;
	static constexpr float _edge = 0.9999f;
	static constexpr float _infiniteStartWidth = 640.0f;
	static constexpr float _infiniteStartHeight = 360.0f;
	static constexpr int   _groundBins = 512;
	static constexpr float _groundPercentile = 0.99f;

	static std::uint64_t key(std::int32_t chunkX, std::int32_t chunkY) noexcept;
	Chunk			   *findChunk(std::int32_t chunkX, std::int32_t chunkY) const;
	Chunk			   *chunkAt(std::int32_t x, std::int32_t y, bool create);
	std::size_t			local(std::int32_t x, std::int32_t y) const noexcept;
	bool				canCreateChunk() const noexcept;
	Target				resolve(std::int32_t x, std::int32_t y) const;
	World			   &place(std::size_t index, std::int32_t x, std::int32_t y);
	World			   &unplace(const Particle &particle);
	World			   &wakeAround(std::int32_t x, std::int32_t y);
	bool				displace(std::size_t index, const Target &target, int dx,
								 int dy);
	Move				axisStep(std::size_t index, float &offset, float &velocity,
								 float step, int dx, int dy, float restitution);

	World			  &createFixedChunks();
	World			  &spawnPreset();
	World			  &fillDisk(std::size_t material, raylib::Vector2 centre,
								float inner, float outer);
	World			  &fillRect(std::size_t material, raylib::Rectangle area);
	StepContext		   contextFor(float dt, const Settings &settings);
	float			   groundHeight(float upX, float upY) const;
	std::vector<Chunk *> awakeChunksInOrder(const StepContext &context) const;
	World			  &scan(Chunk &chunk, const StepContext &context);
	World			  &despawnFar();
	World			  &settleChunks();
	World			  &refreshPixels(Chunk &chunk);
	raylib::Color	   pixelFor(const Chunk &chunk, const Particle &particle) const;

  public:
	World(const Settings::World &config, const MaterialRegistry &materials);
	World(World &&other) = delete;
	World(const World &other) = delete;
	World &operator=(World &&other) = delete;
	World &operator=(const World &other) = delete;
	~World() noexcept override = default;

	World &step(float dt, const Settings &settings);
	World &draw(const Settings::Render &render, raylib::Rectangle view,
				float zoom);
	World &wakeAll();
	World &redrawAll();

	Spawn spawn(std::size_t material, std::int32_t x, std::int32_t y,
				bool replace);
	bool  erase(std::int32_t x, std::int32_t y);

	Particle &particle(std::size_t index) noexcept;
	Cell	  probe(std::int32_t x, std::int32_t y) const;
	bool	  isBlocked(const Particle &particle, int direction) const;
	Move	  tryMove(std::size_t index, int dx, int dy);
	bool	  travel(std::size_t index, const StepContext &context,
					 const Substance::Properties &properties, float accelerationX,
					 float accelerationY);
	World	 &remove(std::size_t index);
	World	 &keepAwake(std::size_t index);
	Random	 &random() noexcept;

	const Particle		   *particleAt(std::int32_t x, std::int32_t y) const;
	const MaterialRegistry &getMaterials() const noexcept;
	const Settings::World  &getConfig() const noexcept;
	bool					isFixed() const noexcept;
	bool					contains(raylib::Vector2 position) const noexcept;
	raylib::Rectangle		getStartArea() const noexcept;
	std::size_t				getParticleCount() const noexcept;
	std::size_t				getCapacity() const noexcept;
	std::size_t				getChunkCount() const noexcept;
	std::size_t				getAwakeChunkCount() const noexcept;
	bool					isChunkLimitHit() const noexcept;
	std::size_t				getSteppedCount() const noexcept;
	bool					isAsleep(const Particle &particle) const noexcept;
	float					getGround() const noexcept;

	std::string_view className() const noexcept override;
};

#endif // WORLD_HPP
