#ifndef SETTINGS_HPP
#define SETTINGS_HPP

#include "Keymap.hpp"
#include "Object.hpp"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Every setting is a plain field read directly by the simulation, plus an
// Entry that gives it a range, a default, a label and listeners. The panel,
// the JSON file and "Reset to defaults" are all generated from the entries.
class Settings : public Object {
  public:
	enum class WorldMode : std::size_t { Fixed, Infinite };
	enum class Edge : std::size_t { Wall, Void, Wrap };
	enum class Preset : std::size_t {
		Empty,
		FlatGround,
		Planet,
		Hourglass,
		Volcano,
		Rain,
		Binary,
		DamBreak,
		UTube,
		GasChamber
	};

	struct Time {
		float tickRate = 60.0f;
		float speed = 1.0f;
		float maxStepsPerFrame = 8.0f;
		bool  particleSleep = true;
		float sleepTicks = 10.0f;
		float threads = 0.0f;
	};

	struct World {
		std::size_t mode = 0;
		float		width = 640.0f;
		float		height = 360.0f;
		std::size_t edgeTop = 0;
		std::size_t edgeBottom = 0;
		std::size_t edgeLeft = 0;
		std::size_t edgeRight = 0;
		std::size_t chunkSize = 2;
		float		maxChunks = 4096.0f;
		float		despawnDistance = 4096.0f;
		float		seed = 1337.0f;
		std::size_t preset = 1;
		float		maxParticles = 1000000.0f;

		WorldMode	getMode() const noexcept;
		Edge		getEdge(std::size_t side) const noexcept;
		Preset		getPreset() const noexcept;
		int			getChunkCells() const noexcept;
	};

	struct Gravity {
		bool  uniform = true;
		float uniformStrength = 50.0f;
		float uniformAngle = 90.0f;
		float maxSpeed = 8.0f;
		float airResistance = 0.05f;
		bool  nbody = false;
		float strength = 8.0f;
		float theta = 0.6f;
		float softening = 3.0f;
		float minimum = 2.0f;
		float gasMass = 0.0f;
		float attractorMass = 20000.0f;
		bool  bodyMotion = true;
		float bodyInterval = 10.0f;
		float bodyMinCells = 50.0f;
	};

	struct Atmosphere {
		bool  enabled = true;
		float airDensity = 0.0012f;
		float scaleHeight = 50.0f;
		float stiffness = 2.0f;
		float bandThickness = 12.0f;
	};

	struct Thermal {
		bool  enabled = true;
		float rate = 5.0f;
		float airConductivity = 0.002f;
		float ambient = 20.0f;
		float lapseRate = 0.25f;
		bool  latentHeat = true;
		bool  reactions = true;
	};

	enum class FluidModel : std::size_t { Rules, Forces };

	// How liquids and gases move (M10): the falling-sand rules, or forces
	// from their neighbours within `radius` cells.
	struct Fluids {
		std::size_t model = 0;
		float		radius = 2.0f;
		// Random acceleration on a gas cell per tick, × sqrt(T in kelvin).
		float		thermalKick = 32.0f;
		float		pressureCycles = 3.0f; // CPU: V-cycles per tick at most
		float		gpuSweeps = 32.0f;	   // GPU: red-black sweeps per tick
		float		forceCap = 0.0f;	   // largest neighbour force, 0 = none

		FluidModel getModel() const noexcept;
	};

	enum class RenderMode : std::size_t {
		Material,
		Temperature,
		Velocity,
		Density,
		Sleeping,
		Body,
		Force,
		Pressure
	};

	struct Render {
		std::size_t mode = 0;
		float fpsLimit = 120.0f;
		float uiScale = 1.0f;
		bool  worldBorder = true;
		bool  chunkBorders = false;
		bool  reactionFlash = true;
		bool  showTree = false;
		bool  showMassCentres = false;
		bool  showField = false;
		bool  showBands = false;
		bool  showBodies = false;
		bool  showForces = false;
	};

	enum class BrushShape : std::size_t { Circle, Square };
	enum class BrushTool : std::size_t { Paint, Heat, Cool, Inspect };

	struct Brush {
		std::size_t tool = 0;
		float		radius = 4.0f;
		std::size_t shape = 0;
		float		density = 0.5f;
		bool		replace = false;
		float		heatRate = 500.0f;

		BrushShape getShape() const noexcept;
		BrushTool  getTool() const noexcept;
	};

	enum class Compute : std::size_t { Auto, Cpu, Gpu };

	// One Auto / CPU / GPU choice per simulation. Viewer settings: world
	// files don't carry them.
	struct ComputeModes {
		std::size_t gravityField = 0;
		std::size_t gravityTree = 0;
		std::size_t heat = 0;
		std::size_t scan = 0;
		std::size_t reactions = 0;
		std::size_t bodies = 0;
		std::size_t fluids = 0;
		bool		compareGravity = false;
		bool		compareHeat = false;
		bool		compareFluids = false;

		Compute getGravityField() const noexcept;
		Compute getGravityTree() const noexcept;
		Compute getHeat() const noexcept;
		Compute getScan() const noexcept;
		Compute getReactions() const noexcept;
		Compute getBodies() const noexcept;
		Compute getFluids() const noexcept;
	};

	struct Debug {
		bool overlay = true;
		bool statusBar = true;
	};

	struct Entry {
		enum class Kind { Number, Toggle, Choice };

		Kind					 kind = Kind::Number;
		std::string				 section;
		std::string				 key;
		std::string				 label;
		float					 min = 0.0f;
		float					 max = 0.0f;
		float					 step = 0.0f;
		std::vector<std::string> options;
		float					*number = nullptr;
		bool					*toggle = nullptr;
		std::size_t				*choice = nullptr;
		float					 defaultNumber = 0.0f;
		bool					 defaultToggle = false;
		std::size_t				 defaultChoice = 0;
		std::function<bool()>	 visible;

		bool isVisible() const;
	};

	struct Section {
		std::string		   key;
		std::string		   label;
		std::vector<Entry> entries;
	};

	struct LoadResult {
		bool					 found = false;
		bool					 parsed = false;
		std::vector<std::string> warnings;
	};

	using Listener = std::function<void(const Entry *changed)>;

	static constexpr std::size_t sideTop = 0;
	static constexpr std::size_t sideBottom = 1;
	static constexpr std::size_t sideLeft = 2;
	static constexpr std::size_t sideRight = 3;

	Time	time;
	World	world;
	Gravity	   gravity;
	Atmosphere atmosphere;
	Thermal	   thermal;
	Fluids	   fluids;
	Render	   render;
	Brush	brush;
	ComputeModes compute;
	Debug	debug;
	Keymap	keys;

  private:
	std::vector<Section>  _sections;
	std::vector<Listener> _listeners;

	Section &addSection(const std::string &key, const std::string &label);
	Entry	&number(Section &section, const std::string &key,
					const std::string &label, float &field, float min,
					float max, float step);
	Entry	&toggle(Section &section, const std::string &key,
					const std::string &label, bool &field);
	Entry	&choice(Section &section, const std::string &key,
					const std::string &label, std::size_t &field,
					const std::vector<std::string> &options);
	void	 notify(const Entry *changed) const;

  public:
	Settings();
	Settings(Settings &&other) = delete;
	Settings(const Settings &other) = delete;
	Settings &operator=(Settings &&other) = delete;
	Settings &operator=(const Settings &other) = delete;
	~Settings() noexcept override = default;

	std::vector<Section>	   &getSections() noexcept;
	const std::vector<Section> &getSections() const noexcept;
	Section					   *findSection(std::string_view key) noexcept;
	Entry *findEntry(std::string_view section, std::string_view key) noexcept;

	Settings &setNumber(Entry &entry, float value);
	Settings &setToggle(Entry &entry, bool value);
	Settings &setChoice(Entry &entry, std::size_t value);
	Settings &reset(Section &section);
	Settings &addListener(const Listener &listener);

	LoadResult	load(const std::string &path);
	bool		save(const std::string &path, std::string &error) const;
	// The same as JSON text; `only` limits it to some sections (a saved
	// world carries the physics sections, not the viewer's preferences).
	LoadResult	loadText(const std::string &text,
						 const std::vector<std::string> &only = {});
	std::string dumpText(const std::vector<std::string> &only = {}) const;

	std::string_view className() const noexcept override;
};

#endif // SETTINGS_HPP
