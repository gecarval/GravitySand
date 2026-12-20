#include "Settings.hpp"

#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

using Json = nlohmann::json;

static const std::vector<std::string> edgeNames = {"Wall", "Void", "Wrap"};
static const int					  chunkSizes[] = {16, 32, 64, 128, 256};

Settings::FluidModel Settings::Fluids::getModel() const noexcept {
	return model == 1 ? FluidModel::Forces : FluidModel::Rules;
}

Settings::WorldMode Settings::World::getMode() const noexcept {
	return static_cast<WorldMode>(mode);
}

Settings::Edge Settings::World::getEdge(std::size_t side) const noexcept {
	const std::size_t edges[] = {edgeTop, edgeBottom, edgeLeft, edgeRight};
	return static_cast<Edge>(edges[side]);
}

Settings::Preset Settings::World::getPreset() const noexcept {
	return static_cast<Preset>(preset);
}

Settings::BrushShape Settings::Brush::getShape() const noexcept {
	return static_cast<BrushShape>(shape);
}

Settings::BrushTool Settings::Brush::getTool() const noexcept {
	return static_cast<BrushTool>(tool);
}

Settings::Compute Settings::ComputeModes::getGravityField() const noexcept {
	return static_cast<Compute>(gravityField);
}

Settings::Compute Settings::ComputeModes::getGravityTree() const noexcept {
	return static_cast<Compute>(gravityTree);
}

Settings::Compute Settings::ComputeModes::getFluids() const noexcept {
	return static_cast<Compute>(fluids);
}

Settings::Compute Settings::ComputeModes::getHeat() const noexcept {
	return static_cast<Compute>(heat);
}

Settings::Compute Settings::ComputeModes::getScan() const noexcept {
	return static_cast<Compute>(scan);
}

Settings::Compute Settings::ComputeModes::getReactions() const noexcept {
	return static_cast<Compute>(reactions);
}

Settings::Compute Settings::ComputeModes::getBodies() const noexcept {
	return static_cast<Compute>(bodies);
}

int Settings::World::getChunkCells() const noexcept {
	return chunkSizes[std::min(chunkSize, std::size(chunkSizes) - 1)];
}

bool Settings::Entry::isVisible() const {
	return !visible || visible();
}

Settings::Settings() {
	Section &timeSection = addSection("time", "Time");
	number(timeSection, "tickRate", "Ticks per second", time.tickRate, 10, 240,
		   1);
	number(timeSection, "speed", "Simulation speed", time.speed, 0.1f, 8,
		   0.1f);
	number(timeSection, "maxStepsPerFrame", "Max ticks per frame",
		   time.maxStepsPerFrame, 1, 32, 1);
	toggle(timeSection, "particleSleep", "Resting particles sleep",
		   time.particleSleep);
	number(timeSection, "sleepTicks", "Sleep after (ticks at rest)",
		   time.sleepTicks, 1, 250, 1)
		.visible = [this] { return time.particleSleep; };
	number(timeSection, "threads", "Simulation threads (0 = all cores)",
		   time.threads, 0, 64, 1);

	Section &worldSection = addSection("world", "World");
	const auto isFixed = [this] {
		return world.getMode() == WorldMode::Fixed;
	};
	const auto isInfinite = [this] {
		return world.getMode() == WorldMode::Infinite;
	};
	choice(worldSection, "mode", "Mode", world.mode, {"Fixed", "Infinite"});
	number(worldSection, "width", "Width (cells)", world.width, 64, 4096, 16)
		.visible = isFixed;
	number(worldSection, "height", "Height (cells)", world.height, 64, 4096, 16)
		.visible = isFixed;
	choice(worldSection, "edgeTop", "Top edge", world.edgeTop, edgeNames)
		.visible = isFixed;
	choice(worldSection, "edgeBottom", "Bottom edge", world.edgeBottom,
		   edgeNames)
		.visible = isFixed;
	choice(worldSection, "edgeLeft", "Left edge", world.edgeLeft, edgeNames)
		.visible = isFixed;
	choice(worldSection, "edgeRight", "Right edge", world.edgeRight, edgeNames)
		.visible = isFixed;
	choice(worldSection, "chunkSize", "Chunk size (cells)", world.chunkSize,
		   {"16", "32", "64", "128", "256"})
		.visible = isInfinite;
	number(worldSection, "maxChunks", "Chunk limit", world.maxChunks, 16,
		   65536, 16)
		.visible = isInfinite;
	number(worldSection, "despawnDistance", "Despawn distance (cells)",
		   world.despawnDistance, 256, 100000, 64)
		.visible = isInfinite;
	number(worldSection, "seed", "Seed", world.seed, 0, 9999999, 1);
	choice(worldSection, "preset", "Starting preset", world.preset,
		   {"Empty", "Flat ground", "Planet", "Hourglass", "Volcano", "Rain",
			"Binary", "Dam break", "U-tube", "Gas chamber"});
	number(worldSection, "maxParticles", "Particle limit", world.maxParticles,
		   10000, 4000000, 10000);

	Section &gravitySection = addSection("gravity", "Gravity");
	toggle(gravitySection, "uniform", "Uniform gravity", gravity.uniform);
	number(gravitySection, "uniformStrength", "Uniform strength",
		   gravity.uniformStrength, 0, 1000, 1);
	number(gravitySection, "uniformAngle", "Uniform direction (deg, 90 = down)",
		   gravity.uniformAngle, 0, 360, 1);
	number(gravitySection, "maxSpeed", "Max speed (cells per tick)",
		   gravity.maxSpeed, 1, 32, 1);
	number(gravitySection, "airResistance",
		   "Air resistance (heavier falls faster, 0 = vacuum)",
		   gravity.airResistance, 0, 1, 0.005f);
	toggle(gravitySection, "nbody", "N-body gravity (Barnes-Hut)",
		   gravity.nbody);
	const auto hasNbody = [this] { return gravity.nbody; };
	number(gravitySection, "strength", "G (n-body strength)", gravity.strength,
		   0, 100, 0.1f)
		.visible = hasNbody;
	number(gravitySection, "theta", "Theta (accuracy, lower = exact)",
		   gravity.theta, 0.1f, 1.5f, 0.05f)
		.visible = hasNbody;
	number(gravitySection, "softening", "Softening (cells)",
		   gravity.softening, 0.5f, 32, 0.5f)
		.visible = hasNbody;
	number(gravitySection, "gasMass", "Gas mass (0 = gases weigh nothing)",
		   gravity.gasMass, 0, 1, 0.01f)
		.visible = hasNbody;
	toggle(gravitySection, "bodyMotion",
		   "Bodies pull each other as a whole (n-body, no uniform)",
		   gravity.bodyMotion)
		.visible = hasNbody;
	const auto hasBodies = [this] { return gravity.nbody && gravity.bodyMotion; };
	number(gravitySection, "bodyInterval", "Find bodies every (ticks)",
		   gravity.bodyInterval, 1, 120, 1)
		.visible = hasBodies;
	number(gravitySection, "bodyMinCells", "Smallest body (cells)",
		   gravity.bodyMinCells, 4, 4096, 1)
		.visible = hasBodies;
	number(gravitySection, "minimum",
		   "Weakest pull that still means down (cells/s2)", gravity.minimum,
		   0, 50, 0.1f);
	number(gravitySection, "attractorMass",
		   "Mass of new attractors (right click)", gravity.attractorMass, 0,
		   1000000, 100);

	Section &atmosphereSection = addSection("atmosphere", "Air");
	toggle(atmosphereSection, "enabled", "Gases settle in height bands",
		   atmosphere.enabled);
	const auto hasAtmosphere = [this] { return atmosphere.enabled; };
	number(atmosphereSection, "airDensity", "Air density at the ground",
		   atmosphere.airDensity, 0.0001f, 0.01f, 0.0001f)
		.visible = hasAtmosphere;
	number(atmosphereSection, "scaleHeight", "Scale height (cells)",
		   atmosphere.scaleHeight, 5, 500, 1)
		.visible = hasAtmosphere;
	number(atmosphereSection, "stiffness", "Pull toward the band",
		   atmosphere.stiffness, 0.1f, 20, 0.1f)
		.visible = hasAtmosphere;
	number(atmosphereSection, "bandThickness", "Band thickness (cells)",
		   atmosphere.bandThickness, 0, 200, 1)
		.visible = hasAtmosphere;

	Section &thermalSection = addSection("thermal", "Heat");
	toggle(thermalSection, "enabled", "Heat flows between particles",
		   thermal.enabled);
	const auto hasHeat = [this] { return thermal.enabled; };
	number(thermalSection, "rate", "Heat flow speed", thermal.rate, 0, 50,
		   0.1f)
		.visible = hasHeat;
	number(thermalSection, "airConductivity", "Air conductivity",
		   thermal.airConductivity, 0, 0.1f, 0.0005f)
		.visible = hasHeat;
	number(thermalSection, "ambient", "Ambient temperature (C)",
		   thermal.ambient, -100, 200, 1);
	number(thermalSection, "lapseRate", "Air cools with height (C per cell)",
		   thermal.lapseRate, 0, 5, 0.01f);
	toggle(thermalSection, "reactions", "Reactions", thermal.reactions);
	toggle(thermalSection, "latentHeat",
		   "Latent heat (melting and boiling cost energy)",
		   thermal.latentHeat)
		.visible = [this] { return thermal.reactions; };

	Section &fluidsSection = addSection("fluids", "Fluids");
	choice(fluidsSection, "model", "Fluid model", fluids.model,
		   {"Rules", "Forces"});
	number(fluidsSection, "radius", "Neighbour radius (cells)", fluids.radius,
		   1, 4, 1)
		.visible = [this] { return fluids.getModel() == FluidModel::Forces; };
	number(fluidsSection, "thermalKick", "Gas thermal kick (× sqrt K)",
		   fluids.thermalKick, 0, 100, 1)
		.visible = [this] { return fluids.getModel() == FluidModel::Forces; };
	number(fluidsSection, "pressureCycles", "Pressure V-cycles per tick (CPU)",
		   fluids.pressureCycles, 1, 20, 1)
		.visible = [this] { return fluids.getModel() == FluidModel::Forces; };
	number(fluidsSection, "gpuSweeps", "Pressure sweeps per tick (GPU)",
		   fluids.gpuSweeps, 4, 256, 4)
		.visible = [this] { return fluids.getModel() == FluidModel::Forces; };
	number(fluidsSection, "forceCap", "Force cap (cells/s2, 0 = none)",
		   fluids.forceCap, 0, 5000, 10)
		.visible = [this] { return fluids.getModel() == FluidModel::Forces; };

	Section &renderSection = addSection("render", "Render");
	choice(renderSection, "mode", "Colour by", render.mode,
		   {"Material", "Temperature", "Velocity", "Density", "Sleeping",
			"Body", "Force", "Pressure"});
	number(renderSection, "fpsLimit", "FPS limit (0 = none)", render.fpsLimit,
		   0, 360, 1);
	number(renderSection, "uiScale", "UI scale", render.uiScale, 0.75f, 3,
		   0.05f);
	toggle(renderSection, "worldBorder", "World border", render.worldBorder);
	toggle(renderSection, "chunkBorders", "Chunk borders (awake in green)",
		   render.chunkBorders);
	toggle(renderSection, "reactionFlash", "Flash cells that just reacted",
		   render.reactionFlash);
	toggle(renderSection, "showTree", "Gravity: quadtree", render.showTree);
	toggle(renderSection, "showMassCentres", "Gravity: centres of mass",
		   render.showMassCentres);
	toggle(renderSection, "showField", "Gravity: field arrows",
		   render.showField);
	toggle(renderSection, "showBands", "Gravity: height contours and bands",
		   render.showBands);
	toggle(renderSection, "showBodies", "Gravity: bodies (extent, velocity)",
		   render.showBodies);
	toggle(renderSection, "showForces", "Fluids: force arrows (zoomed in)",
		   render.showForces);

	Section &brushSection = addSection("brush", "Brush");
	choice(brushSection, "tool", "Tool (H heat, C cool, I inspect, 1-0 paint)",
		   brush.tool, {"Paint", "Heat", "Cool", "Inspect"});
	number(brushSection, "radius", "Radius (Ctrl + wheel)", brush.radius, 0.5f,
		   64, 0.5f);
	choice(brushSection, "shape", "Shape", brush.shape, {"Circle", "Square"});
	number(brushSection, "density", "Spray density", brush.density, 0.01f, 1,
		   0.01f);
	toggle(brushSection, "replace", "Paint over particles", brush.replace);
	number(brushSection, "heatRate", "Heat / cool rate (C per second)",
		   brush.heatRate, 10, 5000, 10);

	const std::vector<std::string> paths = {"Auto", "CPU", "GPU"};
	Section &computeSection = addSection("compute", "Compute");
	choice(computeSection, "gravityField", "Gravity field", compute.gravityField,
		   paths);
	choice(computeSection, "gravityTree", "Gravity tree build",
		   compute.gravityTree, paths);
	choice(computeSection, "heat", "Heat", compute.heat, paths);
	choice(computeSection, "scan", "Falling-sand scan (no GPU path yet)",
		   compute.scan, paths);
	choice(computeSection, "reactions", "Reactions (no GPU path yet)",
		   compute.reactions, paths);
	choice(computeSection, "bodies", "Body motion (no GPU path yet)",
		   compute.bodies, paths);
	choice(computeSection, "fluids", "Fluid forces and pressure (Forces model)",
		   compute.fluids, paths);
	toggle(computeSection, "compareGravity",
		   "Compare gravity on CPU and GPU every tick (slow)",
		   compute.compareGravity);
	toggle(computeSection, "compareHeat",
		   "Compare heat on CPU and GPU every tick (slow)", compute.compareHeat);
	toggle(computeSection, "compareFluids",
		   "Compare fluid forces on CPU and GPU every tick (slow)",
		   compute.compareFluids);

	Section &debugSection = addSection("debug", "Debug");
	toggle(debugSection, "overlay", "Debug overlay (F3)", debug.overlay);
	toggle(debugSection, "statusBar", "Status bar", debug.statusBar);
}

Settings::Section &Settings::addSection(const std::string &key,
										const std::string &label) {
	_sections.push_back(Section{key, label, {}});
	return _sections.back();
}

static Settings::Entry makeEntry(Settings::Entry::Kind kind,
							   const std::string &key,
							   const std::string &label) {
	Settings::Entry entry;
	entry.kind = kind;
	entry.key = key;
	entry.label = label;
	return entry;
}

Settings::Entry &Settings::number(Section &section, const std::string &key,
								  const std::string &label, float &field,
								  float min, float max, float step) {
	Entry entry = makeEntry(Entry::Kind::Number, key, label);
	entry.section = section.key;
	entry.min = min;
	entry.max = max;
	entry.step = step;
	entry.number = &field;
	entry.defaultNumber = field;
	section.entries.push_back(entry);
	return section.entries.back();
}

Settings::Entry &Settings::toggle(Section &section, const std::string &key,
								  const std::string &label, bool &field) {
	Entry entry = makeEntry(Entry::Kind::Toggle, key, label);
	entry.section = section.key;
	entry.toggle = &field;
	entry.defaultToggle = field;
	section.entries.push_back(entry);
	return section.entries.back();
}

Settings::Entry &Settings::choice(Section &section, const std::string &key,
								  const std::string &label, std::size_t &field,
								  const std::vector<std::string> &options) {
	Entry entry = makeEntry(Entry::Kind::Choice, key, label);
	entry.section = section.key;
	entry.options = options;
	entry.choice = &field;
	entry.defaultChoice = field;
	section.entries.push_back(entry);
	return section.entries.back();
}

void Settings::notify(const Entry *changed) const {
	for (const Listener &listener : _listeners) listener(changed);
}

std::vector<Settings::Section> &Settings::getSections() noexcept {
	return _sections;
}

const std::vector<Settings::Section> &Settings::getSections() const noexcept {
	return _sections;
}

Settings::Section *Settings::findSection(std::string_view key) noexcept {
	for (Section &section : _sections)
		if (section.key == key) return &section;
	return nullptr;
}

Settings::Entry *Settings::findEntry(std::string_view section,
									std::string_view key) noexcept {
	Section *found = findSection(section);
	if (found == nullptr) return nullptr;
	for (Entry &entry : found->entries)
		if (entry.key == key) return &entry;
	return nullptr;
}

static float snap(float value, float min, float max, float step) {
	if (!std::isfinite(value)) return min;
	if (step >= 1.0f) value = std::round(value);
	return std::clamp(value, min, max);
}

Settings &Settings::setNumber(Entry &entry, float value) {
	*entry.number = snap(value, entry.min, entry.max, entry.step);
	notify(&entry);
	return *this;
}

Settings &Settings::setToggle(Entry &entry, bool value) {
	*entry.toggle = value;
	notify(&entry);
	return *this;
}

Settings &Settings::setChoice(Entry &entry, std::size_t value) {
	if (value < entry.options.size()) *entry.choice = value;
	notify(&entry);
	return *this;
}

Settings &Settings::reset(Section &section) {
	for (Entry &entry : section.entries) {
		if (entry.number) *entry.number = entry.defaultNumber;
		if (entry.toggle) *entry.toggle = entry.defaultToggle;
		if (entry.choice) *entry.choice = entry.defaultChoice;
	}
	notify(nullptr);
	return *this;
}

Settings &Settings::addListener(const Listener &listener) {
	_listeners.push_back(listener);
	return *this;
}

static std::string formatNumber(float value) {
	char text[32];
	std::snprintf(text, sizeof(text), "%g", static_cast<double>(value));
	return text;
}

static bool isWhole(float step) {
	return step >= 1.0f && std::floor(step) == step;
}

static void readNumber(Settings::Entry &entry, const Json &value,
					   const std::string &name,
					   std::vector<std::string> &warnings) {
	if (!value.is_number()) {
		warnings.push_back(name + ": expected a number, kept default");
		return;
	}
	const float raw = value.get<float>();
	const float fixed = snap(raw, entry.min, entry.max, entry.step);
	if (fixed != raw && std::isfinite(raw) &&
		(raw < entry.min || raw > entry.max))
		warnings.push_back(name + ": " + formatNumber(raw) +
						   " is out of range, clamped to " +
						   formatNumber(fixed));
	*entry.number = fixed;
}

static void readChoice(Settings::Entry &entry, const Json &value,
					   const std::string &name,
					   std::vector<std::string> &warnings) {
	if (value.is_string()) {
		const std::string text = value.get<std::string>();
		const auto found =
			std::find(entry.options.begin(), entry.options.end(), text);
		if (found != entry.options.end()) {
			*entry.choice =
				static_cast<std::size_t>(found - entry.options.begin());
			return;
		}
	} else if (value.is_number_unsigned() &&
			   value.get<std::size_t>() < entry.options.size()) {
		*entry.choice = value.get<std::size_t>();
		return;
	}
	warnings.push_back(name + ": not one of the options, kept default");
}

static void readEntry(Settings::Entry &entry, const Json &value,
					  const std::string			&name,
					  std::vector<std::string> &warnings) {
	switch (entry.kind) {
	case Settings::Entry::Kind::Number:
		readNumber(entry, value, name, warnings);
		break;
	case Settings::Entry::Kind::Toggle:
		if (value.is_boolean())
			*entry.toggle = value.get<bool>();
		else
			warnings.push_back(name + ": expected true or false, kept default");
		break;
	case Settings::Entry::Kind::Choice:
		readChoice(entry, value, name, warnings);
		break;
	}
}

static Settings::Entry *findEntry(Settings::Section &section,
								  const std::string &key) {
	for (Settings::Entry &entry : section.entries)
		if (entry.key == key) return &entry;
	return nullptr;
}

static void readSection(Settings::Section &section, const Json &values,
						std::vector<std::string> &warnings) {
	if (!values.is_object()) {
		warnings.push_back(section.key + ": expected an object, kept defaults");
		return;
	}
	for (const auto &[key, value] : values.items()) {
		const std::string name = section.key + "." + key;
		Settings::Entry	 *entry = findEntry(section, key);
		if (entry == nullptr)
			warnings.push_back(name + ": unknown setting, ignored");
		else
			readEntry(*entry, value, name, warnings);
	}
}

// Only the entries in the file change; a missing or broken file leaves the
// defaults in place and the caller decides whether to warn.
static void readKeys(Keymap &keys, const Json &values,
					 std::vector<std::string> &warnings) {
	if (!values.is_object()) {
		warnings.push_back("keys: expected an object, kept defaults");
		return;
	}
	for (const auto &[name, spec] : values.items()) {
		std::size_t i = 0;
		while (i < Keymap::count &&
			   name != Keymap::key(static_cast<Keymap::Action>(i)))
			++i;
		if (i == Keymap::count) {
			warnings.push_back("keys." + name + ": unknown action, ignored");
			continue;
		}
		if (!spec.is_string() ||
			!keys.set(static_cast<Keymap::Action>(i), spec.get<std::string>()))
			warnings.push_back("keys." + name +
							   ": not a key like \"F5\" or \"CTRL+Z\", kept " +
							   keys.spec(static_cast<Keymap::Action>(i)));
	}
}

static bool wanted(const std::vector<std::string> &only,
				   const std::string			  &key) {
	return only.empty() ||
		   std::find(only.begin(), only.end(), key) != only.end();
}

Settings::LoadResult Settings::load(const std::string &path) {
	std::ifstream file(path);
	if (!file) return LoadResult{};
	std::stringstream buffer;
	buffer << file.rdbuf();
	return loadText(buffer.str());
}

Settings::LoadResult Settings::loadText(const std::string			   &text,
										const std::vector<std::string> &only) {
	LoadResult result;
	result.found = true;
	Json json;
	try {
		json = Json::parse(text);
	} catch (const Json::parse_error &error) {
		result.warnings.push_back(std::string("not valid JSON: ") +
								  error.what());
		return result;
	}
	if (!json.is_object()) {
		result.warnings.push_back("expected a JSON object at the top level");
		return result;
	}
	result.parsed = true;
	// Before the per-simulation switches, "debug.compute" and
	// "debug.compareCompute" drove gravity and heat together.
	Json legacy = Json::object();
	if (wanted(only, "debug") && json.contains("debug") &&
		json["debug"].is_object())
		for (const char *old : {"compute", "compareCompute"})
			if (json["debug"].contains(old)) {
				legacy[old] = json["debug"][old];
				json["debug"].erase(old);
			}
	for (const auto &[key, values] : json.items()) {
		if (!wanted(only, key)) continue;
		if (key == "keys") {
			readKeys(keys, values, result.warnings);
			continue;
		}
		Section *section = findSection(key);
		if (section == nullptr)
			result.warnings.push_back(key + ": unknown section, ignored");
		else
			readSection(*section, values, result.warnings);
	}
	if (!legacy.empty() && !json.contains("compute") && wanted(only, "compute")) {
		Section &section = *findSection("compute");
		const std::pair<const char *, const char *> moves[] = {
			{"compute", "gravityField"},
			{"compute", "gravityTree"},
			{"compute", "heat"},
			{"compareCompute", "compareGravity"},
			{"compareCompute", "compareHeat"}};
		for (const auto &[from, to] : moves)
			if (legacy.contains(from))
				readEntry(*::findEntry(section, to), legacy[from],
						  std::string("debug.") + from, result.warnings);
	}
	notify(nullptr);
	return result;
}

static Json writeEntry(const Settings::Entry &entry) {
	switch (entry.kind) {
	case Settings::Entry::Kind::Number:
		if (isWhole(entry.step))
			return static_cast<long long>(std::lround(*entry.number));
		return *entry.number;
	case Settings::Entry::Kind::Toggle:
		return *entry.toggle;
	case Settings::Entry::Kind::Choice:
		return entry.options[*entry.choice];
	}
	return nullptr;
}

// Written to a temporary file first so a crash mid-write never leaves a
// half-written settings file behind.
std::string Settings::dumpText(const std::vector<std::string> &only) const {
	Json json = Json::object();
	for (const Section &section : _sections) {
		if (!wanted(only, section.key)) continue;
		Json &values = json[section.key] = Json::object();
		for (const Entry &entry : section.entries)
			values[entry.key] = writeEntry(entry);
	}
	if (wanted(only, "keys")) {
		Json &values = json["keys"] = Json::object();
		for (std::size_t i = 0; i < Keymap::count; ++i) {
			const auto action = static_cast<Keymap::Action>(i);
			values[Keymap::key(action)] = keys.spec(action);
		}
	}
	return json.dump(2);
}

bool Settings::save(const std::string &path, std::string &error) const {
	const std::string text = dumpText();
	const std::filesystem::path target(path);
	const std::filesystem::path temporary = target.string() + ".tmp";
	std::error_code				code;
	if (target.has_parent_path())
		std::filesystem::create_directories(target.parent_path(), code);
	{
		std::ofstream file(temporary);
		if (!file) {
			error = "cannot write " + temporary.string();
			return false;
		}
		file << text << '\n';
		if (!file) {
			error = "write to " + temporary.string() + " failed";
			return false;
		}
	}
	std::filesystem::rename(temporary, target, code);
	if (code) {
		error = code.message();
		return false;
	}
	return true;
}

std::string_view Settings::className() const noexcept {
	return "Settings";
}
