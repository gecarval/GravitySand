#ifndef WORLD_HPP
#define WORLD_HPP

#include "Chunk.hpp"
#include "GravityField.hpp"
#include "HeatEvaluator.hpp"
#include "FluidEvaluator.hpp"
#include "Substance.hpp"
#include "MaterialRegistry.hpp"
#include "Object.hpp"
#include "Particle.hpp"
#include "Random.hpp"
#include "ReactionTable.hpp"
#include "Rectangle.hpp"
#include "Settings.hpp"
#include "Vector2.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

struct PressureWork;

// A grid of chunks holding one particle per cell. Fixed worlds create all
// their chunks up front and apply edge rules; Infinite worlds create chunks
// as particles reach them and free them once they've been empty a while.
class World : public Object {
  public:
	enum class Cell { Free, Occupied, Blocked, Void };
	enum class Move { Moved, Blocked, Removed };
	enum class Spawn { Spawned, Occupied, Outside, PoolFull, ChunkLimit };

	struct Flash {
		std::int32_t x;
		std::int32_t y;
		float		 time;
	};

	// Gravity as one particle feels it: the pull, "up", the direction it
	// falls in (8 directions) and its height above the surface.
	struct LocalGravity {
		float x = 0.0f;
		float y = 0.0f;
		float strength = 0.0f;
		float upX = 0.0f;
		float upY = 0.0f;
		float height = 0.0f;
		int	  down = 2;
		bool  hasDown = false;
	};

	// A connected lump of solids and liquids that moves as a whole under the
	// pull of the other bodies (M8). Its particles' velocities are relative
	// to its velocity; `carry` is the movement not yet a whole cell. (x, y)
	// is integrated from the velocity, so material flowing inside the body
	// doesn't move it; (measuredX, measuredY) is its particles' centre.
	struct Body {
		double		mass = 0.0;
		double		x = 0.0;
		double		y = 0.0;
		double		measuredX = 0.0;
		double		measuredY = 0.0;
		float		velocityX = 0.0f;
		float		velocityY = 0.0f;
		float		carryX = 0.0f;
		float		carryY = 0.0f;
		float		accelerationX = 0.0f;
		float		accelerationY = 0.0f;
		std::size_t cells = 0;
		float		radius = 0.0f;
	};

	// Neighbour force on one particle (cells/s2), from computeForces().
	struct Force {
		float x = 0.0f;
		float y = 0.0f;
	};

	// Milliseconds spent in each phase of the last tick.
	struct Timings {
		float gravity = 0.0f;
		float bodies = 0.0f;
		float forces = 0.0f;
		float pressure = 0.0f;
		float scan = 0.0f;
		float heat = 0.0f;
		float reactions = 0.0f;
		float settle = 0.0f;
		float total = 0.0f;
	};

	// Which path evaluated the gravity field last tick, and why.
	struct ComputeStatus {
		bool		usedGpu = false;
		std::string reason = "CPU";
		std::size_t samples = 0;
		float		ms = 0.0f;
		float		compareError = 0.0f;
		bool		gpuTree = false;
		bool		heatGpu = false;
		std::string heatReason = "CPU";
		std::size_t heatParticles = 0;
		float		heatMs = 0.0f;
		float		heatCompare = 0.0f;
		bool		fluidsGpu = false;
		std::string fluidsReason = "CPU";
		std::size_t fluidsParticles = 0;
		float		fluidsMs = 0.0f;
		float		fluidsCompare = 0.0f;
		float		fluidsMismatch = 0.0f; // share differing > 0.1% of RMS
		bool		pressureGpu = false;
		std::string pressureReason = "CPU";
		std::size_t pressureCells = 0;
		float		pressureCompare = 0.0f; // max |p_gpu - p_cpu| / max |p_cpu|
		std::string treeReason = "CPU";
		std::string scanReason = "CPU";
		std::string reactionsReason = "CPU";
		std::string bodiesReason = "CPU";
	};

	// Everything a world file holds. Particles refer to materials by index
	// into `materials` (names), so a reordered materials.json still loads.
	struct SavedWorld {
		struct ChunkState {
			std::int32_t x;
			std::int32_t y;
			std::int32_t awake;
			std::int32_t emptyTicks;
			std::int32_t heat;
		};
		std::string						settings;
		std::vector<std::string>		materials;
		std::uint64_t					tick = 0;
		std::uint8_t					parity = 0;
		std::uint64_t					random[4] = {};
		std::vector<GravityField::Mass> attractors;
		std::vector<ChunkState>			chunks;
		std::vector<Particle>			particles;
	};

	struct RestoreResult {
		std::size_t restored = 0;
		std::size_t unknownMaterial = 0;
		std::size_t dropped = 0;
		std::vector<std::string> missingMaterials;
	};

	static constexpr std::size_t npos = static_cast<std::size_t>(-1);
	static constexpr float absoluteZero = -273.15f;
	static constexpr float maxTemperature = 100000.0f;

  private:
	struct Target {
		Cell		 cell;
		std::int32_t x;
		std::int32_t y;
	};

	Settings::World										_config;
	const MaterialRegistry							   &_materials;
	const ReactionTable								   *_reactions;
	Random												_random;
	std::vector<Particle>								_particles;
	std::size_t											_capacity;
	std::unordered_map<std::uint64_t, std::unique_ptr<Chunk>> _chunks;
	// Changes whenever chunks are freed; unique across worlds. Keys the
	// thread-local one-chunk cache in findChunk().
	std::uint64_t										_generation;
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
	std::vector<float>									_heatDelta;
	std::vector<std::uint8_t>							_converted;
	std::vector<std::uint8_t>							_isWater;
	std::vector<std::size_t>							_reactionCounts;
	std::vector<std::size_t>							_reactionRates;
	float												_rateTimer;
	std::vector<Flash>									_flashes;
	std::size_t											_clamped;
	GravityField										_gravity;
	std::vector<GravityField::Mass>						_masses;
	std::vector<GravityField::Mass>						_attractors;
	bool												_fieldMode;
	bool												_uniformOn;
	float												_uniformX;
	float												_uniformY;
	float												_uniformStrength;
	int													_uniformDown;
	float												_gMin;
	float												_phiSurface;
	float												_gSurface;
	// When the surface level was last found (it moves slowly).
	std::uint64_t										_surfaceTick = 0;
	bool												_surfaceKnown = false;
	std::uint64_t										_tick;
	std::size_t											_fieldEvaluations;
	float												_gravityMs;
	int													_blocks;
	Timings												_timings;
	FieldEvaluator									   *_evaluator;
	HeatEvaluator									   *_heatEvaluator;
	FluidEvaluator									   *_fluidEvaluator = nullptr;
	ComputeStatus										_compute;
	Settings::ComputeModes								_computeModes;
	bool												_gpuTree;
	bool												_cpuTreeBuilt;
	double												_treeOriginX;
	double												_treeOriginY;
	GravityField::Params								_params;
	struct ChunkSnapshot {
		std::int32_t		  x;
		std::int32_t		  y;
		std::vector<Particle> particles;
	};
	std::vector<std::vector<ChunkSnapshot>>				_undo;
	std::vector<ChunkSnapshot>							_stroke;
	bool												_recording;
	std::size_t											_tracked;
	std::vector<float>									_trackTemperature;
	std::vector<float>									_trackSpeed;
	int													_farLimit;
	int													_scanThreads;
	bool												_scanParallel;
	std::vector<Body>									_bodies;
	std::vector<std::vector<std::size_t>>				_members;
	// Momentum each body's grains lost this tick, x then y per
	// body, in fixed point so the sum doesn't depend on the thread count.
	std::vector<std::int64_t>							_bodyLoss;
	// Neighbour force per particle (M10), indexed like the pool and
	// recomputed before every scan when the fluid model is Forces; empty
	// otherwise. Only valid until the scan's removals.
	std::vector<Force>									_forces;
	// 1 for a liquid particle whose velocity solvePressure() set this tick
	// (gravity, forces and pressure already integrated): the scan moves it
	// with no further acceleration. Indexed like the pool; empty when off.
	std::vector<std::uint8_t>							_pressured;
	// V-cycles of the last solve.
	int													_pressureIterations = 0;
	// The solve's per-chunk buffers, kept so their memory is reused.
	std::shared_ptr<PressureWork>						_pressureWork;
	// Stop when no cell gains or loses more than this volume (cells) per
	// tick, or after this many multigrid V-cycles.
	static constexpr float								_pressureTolerance = 1e-6f;
	static constexpr int								_pressureCap = 3;
	// Chunk textures live in a few large atlases, so chunks drawn with the
	// same one batch into one draw call. Freed chunks give their slot back.
	std::vector<Texture2D>								_atlases;
	std::vector<int>									_freeSlots;
	int													_nextSlot = 0;
	// Bumped whenever particle indices or materials change (removal,
	// conversion, raw insert): body member lists must be gathered again.
	std::uint64_t										_layout = 0;
	std::uint64_t										_gatheredLayout = ~0ull;
	bool												_bodiesLabelled;
	std::uint64_t										_labelTick;
	std::size_t											_bodyMinCells;
	bool												_pendingOrbit;

	static constexpr int   _wakeTicks = 3;
	static constexpr int   _freeAfterTicks = 600;
	static constexpr float _restSpeed = 0.01f;
	static constexpr float _forceWakeSpeed = 0.5f;
	static constexpr float _solvedWakeSpeed = 0.5f;
	static constexpr float _surfaceCalmSpeed = 2.0f;
	static constexpr float _surfaceCalm = 0.85f;
	static constexpr float _blockedKeep = 0.8f;
	static constexpr float _edge = 0.9999f;
	// How many solved liquid particles one move may step ahead of itself.
	static constexpr int   _aheadDepth = 64;
	static constexpr float _infiniteStartWidth = 640.0f;
	static constexpr float _infiniteStartHeight = 360.0f;
	static constexpr int   _groundBins = 512;
	static constexpr float _groundPercentile = 0.99f;
	static constexpr int   _maxHeatSubsteps = 8;
	static constexpr int   _heatTicks = 30;
	static constexpr std::uint64_t _awakeHeatTicks = 4;
	static constexpr std::uint64_t _sortTicks = 120;
	static constexpr int		   _atlasSize = 2048;
	static constexpr std::size_t   _sortMinParticles = 16384;
	static constexpr float _heatQuiet = 0.01f;
	static constexpr float _maxPairCoefficient = 0.25f;
	static constexpr float _flashSeconds = 0.3f;
	static constexpr std::size_t _maxFlashes = 8192;
	static constexpr int		 _blockSize = 4;
	static constexpr std::uint64_t _fieldRefreshTicks = 30;
	static constexpr std::uint64_t _awakeFieldTicks = 3;
	static constexpr std::uint64_t _surfaceTicks = 10;
	static constexpr float		 _directionSlack = 7.5f;
	static constexpr std::size_t _gpuMinSamples = 2048;
	static constexpr std::size_t _gpuMinMasses = 16384;
	static constexpr std::size_t _gpuMinFluid = 4096;
	static constexpr int		 _gpuPressureIterations = 32;
	static constexpr std::size_t _maxUndo = 32;
	static constexpr std::size_t _maxUndoParticles = 4000000;
	static constexpr std::size_t _historyLength = 600;
	static constexpr float		 _impactSpeed = 1.0f;
	static constexpr int		 _bodyReach = 2;
	static constexpr std::size_t _maxBodies = 65535;
	static constexpr double		 _lossScale = 65536.0;

	// What one chunk's scan writes that isn't in the grid: its own random
	// stream, counters, the gravity of the particle being stepped, its chunk
	// cache, and removals that wait until the pass is over.
	struct ScanState {
		Random					 random;
		std::size_t				 stepped = 0;
		bool					 hasDown = false;
		float					 downX = 0.0f;
		float					 downY = 0.0f;
		std::vector<std::size_t> dead;
		// The chunk being scanned and its context, for stepping a solved
		// liquid particle ahead of the one moving into its cell.
		Chunk					*chunk = nullptr;
		const StepContext		*context = nullptr;
		int						 depth = 0;
	};
	static ScanState *&scanState() noexcept;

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
	World			   &stepOne(std::size_t index, StepContext &local);
	World			   &clearAhead(std::size_t index, int dx, int dy);

	World			  &createFixedChunks();
	World			  &spawnPreset();
	World			  &fillDisk(std::size_t material, raylib::Vector2 centre,
								float inner, float outer);
	World			  &fillRect(std::size_t material, raylib::Rectangle area);
	World &fillWhere(std::size_t material, raylib::Rectangle area,
					 const std::function<bool(float, float)> &inside);
	StepContext		   contextFor(float dt, const Settings &settings);
	float			   groundHeight(float upX, float upY) const;
	std::vector<Chunk *> awakeChunksInOrder(const StepContext &context) const;
	std::vector<Chunk *> sortedChunks() const;
	World			  &scan(Chunk &chunk, const StepContext &context);
	World			  &scanAll(const StepContext &context, const Settings &settings);
	World			  &createScanRing();
	World			  &takeSnapshots();
	World			  &eraseDead(std::vector<std::size_t> &dead);
	Target			   edges(std::int32_t x, std::int32_t y) const;
	World			  &despawnFar();
	World			  &settleChunks();
	float			   ambientAt(Particle &particle,
								 const Settings::Thermal &thermal);
	std::int32_t	   indexAt(const Target &target) const;
	std::vector<Chunk *> heatChunks();
	World			  &finishHeat(const std::vector<Chunk *> &chunks,
								  const std::vector<float> &change, bool showHeat);
	std::int32_t		 heatCode(std::int32_t x, std::int32_t y,
								  const std::vector<std::int32_t> &compact) const;
	World			  &diffuseHeat(const StepContext &context,
								   const Settings::Thermal &thermal);
	World			  &react(const StepContext &context,
							 const Settings::Thermal &thermal);
	bool			   tryReaction(std::size_t index,
								   const ReactionTable::Reaction &rule,
								   const Settings::Thermal &thermal,
								   std::size_t start);
	int				   countAround(const Particle &particle, std::size_t a,
								   std::size_t b) const;
	std::size_t		   findPartner(const Particle &particle,
								   std::size_t material, std::size_t start) const;
	World			  &convert(std::size_t index, std::size_t material,
							   float heat);
	World			  &flash(std::int32_t x, std::int32_t y);
	World			  &removeDuringReactions(std::size_t index, std::size_t start);
	World			  &recordChunk(std::int32_t chunkX, std::int32_t chunkY);
	bool			   insertRaw(const Particle &particle);
	World			  &recordTracked();
	World			  &prepareGravity(const Settings &settings);
	World			  &aggregateMass(Chunk &chunk, const std::vector<float> &mass,
									 const std::vector<std::uint8_t> &gas);
	World			  &evaluateFields();
	World			  &findSurfacePotential();
	bool			   blockField(std::int64_t blockX, std::int64_t blockY,
								  GravityField::Sample &sample) const;
	GravityField::Sample sampleField(float x, float y) const;
	LocalGravity	   gravityFrom(GravityField::Sample sample, float x,
								   float y) const noexcept;
	int				   chooseDown(Particle &particle, float x, float y,
								  bool remember) const noexcept;
	World			  &applyGravity(StepContext &local, Particle &particle);
	World			  &applyForce(StepContext &local, std::size_t index,
								  const Particle &particle) const;
	World			  &updateBodies(const StepContext &context,
									const Settings &settings);
	World			  &labelBodies();
	World			  &gatherBodies();
	World			  &pullBodies(const Settings::Gravity &gravity);
	World			  &moveBodies(const StepContext &context);
	bool			   shiftBody(std::size_t body, int dx, int dy,
								 std::vector<std::size_t> &dead);
	World			  &collideBodies(std::size_t a, std::size_t b);
	World			  &hitWall(std::size_t body, bool alongX);
	World			  &impact(std::size_t body, float dx, float dy);
	void			   loseMomentum(const Particle &particle, float x, float y);
	World			  &applyBodyLoss();
	World			  &computeForces(const StepContext &context,
									 const Settings &settings);
	World			  &solvePressure(const StepContext &context,
									 const Settings &settings);
	World			  &sortParticles();
	World			  &dissolveBodies();
	World			  &startOrbit(float g);
	World			  &lift(std::int32_t x, std::int32_t y);
	World			  &drop(std::size_t index, std::int32_t x, std::int32_t y);
	bool			   touchesAnything(const Particle &particle) const;
	void			   colourPixels(Chunk &chunk) const;
	World			  &uploadPixels(Chunk &chunk);
	raylib::Rectangle  atlasSource(int slot) const noexcept;
	raylib::Color	   pixelFor(const Chunk &chunk, const Particle &particle) const;

  public:
	World(const Settings::World &config, const MaterialRegistry &materials,
		  const ReactionTable *reactions = nullptr);
	World(World &&other) = delete;
	World(const World &other) = delete;
	World &operator=(World &&other) = delete;
	World &operator=(const World &other) = delete;
	~World() noexcept override;

	World &step(float dt, const Settings &settings);
	World &draw(const Settings::Render &render, raylib::Rectangle view,
				float zoom);
	World &wakeAll();
	World &redrawAll();

	Spawn spawn(std::size_t material, std::int32_t x, std::int32_t y,
				bool replace);
	bool  erase(std::int32_t x, std::int32_t y);
	bool  addHeat(std::int32_t x, std::int32_t y, float celsius);

	bool		 save(const std::string &path, const std::string &settingsText,
					  std::string &error) const;
	static bool	 readFile(const std::string &path, SavedWorld &saved,
						  std::string &error);
	RestoreResult restore(const SavedWorld &saved);

	World		&beginStroke();
	World		&endStroke();
	bool		 undo();
	std::size_t	 getUndoDepth() const noexcept;

	bool		 track(std::int32_t x, std::int32_t y);
	World		&untrack() noexcept;
	const Particle *getTracked() const noexcept;
	const std::vector<float> &getTrackedTemperature() const noexcept;
	const std::vector<float> &getTrackedSpeed() const noexcept;

	World &addAttractor(float x, float y, float mass);
	bool   removeAttractorNear(float x, float y, float radius);
	World &clearAttractors();
	const World &drawGravity(const Settings &settings, raylib::Rectangle view,
							 float zoom) const;
	const World &drawForces(const Settings::Render &render,
							raylib::Rectangle view, float zoom) const;

	Particle &particle(std::size_t index) noexcept;
	Cell	  probe(std::int32_t x, std::int32_t y) const;
	Cell	  probeFar(std::int32_t x, std::int32_t y, std::int32_t fromX,
					   std::int32_t fromY) const;
	bool	  isBlocked(const Particle &particle, int direction) const;
	Move	  tryMove(std::size_t index, int dx, int dy);
	bool swapGas(std::size_t index, int dx, int dy);
	bool	  travel(std::size_t index, const StepContext &context,
					 const Substance::Properties &properties, float accelerationX,
					 float accelerationY, Direction *blocked = nullptr);
	World	 &remove(std::size_t index);
	World	 &keepAwake(std::size_t index);
	LocalGravity localGravity(Particle &particle, bool remember);
	LocalGravity gravityAtPoint(float x, float y) const;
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
	int						getScanThreads() const noexcept;
	bool					wasScanParallel() const noexcept;
	bool					isAsleep(const Particle &particle) const noexcept;
	float					getGround() const noexcept;
	const ReactionTable	   *getReactions() const noexcept;
	const std::vector<std::size_t> &getReactionRates() const noexcept;
	std::size_t				getClampedCount() const noexcept;
	std::size_t				countWater() const noexcept;
	bool					isFieldMode() const noexcept;
	const GravityField	   &getGravityField() const noexcept;
	const std::vector<GravityField::Mass> &getAttractors() const noexcept;
	std::size_t				getFieldEvaluations() const noexcept;
	float					getGravityMs() const noexcept;
	float					getSurfacePotential() const noexcept;
	const Timings		   &getTimings() const noexcept;
	const std::vector<Force> &getForces() const noexcept;
	float					pressureAt(std::int32_t x, std::int32_t y) const;
	int						getPressureIterations() const noexcept;
	// Test hook: the force pass and pressure solve alone, no scan.
	World				   &solvePressureOnly(float dt, const Settings &settings);
	World				   &setFieldEvaluator(FieldEvaluator *evaluator) noexcept;
	World				   &setHeatEvaluator(HeatEvaluator *evaluator) noexcept;
	World				   &setFluidEvaluator(FluidEvaluator *evaluator) noexcept;
	const ComputeStatus	   &getComputeStatus() const noexcept;
	const std::vector<Body> &getBodies() const noexcept;
	const Body			   *bodyOf(const Particle &particle) const noexcept;

	std::string_view className() const noexcept override;
};

#endif // WORLD_HPP
