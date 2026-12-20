#include "App.hpp"

#include "GLFunctions.hpp"
#include "Profiler.hpp"

#include <cmath>
#include <ctime>
#include <filesystem>
#include <iterator>

// GLFW is linked inside raylib.
extern "C" gl::Proc glfwGetProcAddress(const char *name);

App::App(raylib::Window &window)
	: _window(window),
	  _mainMenu(_settings,
				MainMenu::Actions{
					[this] { startWorld(); },
					[this] { loadLatestWorld(); },
					[this] { _panel->toggle(); }, [this] { _quit = true; }}),
	  _pauseMenu(PauseMenu::Actions{[this] { closePauseMenu(); },
									[this] {
										saveWorld(std::string(_savesDir) +
												  "/world-" +
												  std::to_string(std::time(nullptr)) +
												  ".gsnd");
									},
									[this] { _panel->toggle(); },
									[this] { goToMainMenu(); },
									[this] { _quit = true; }}),
	  _menuAt(raylib::Vector2::Zero()), _rightPress(raylib::Vector2::Zero()),
	  _rightClicking(false), _showHelp(false), _follow(false),
	  _scene(Scene::MainMenu), _pauseOpen(false),
	  _pausedBeforeMenu(false),
	  _gpuCompute(gl::load(glfwGetProcAddress)), _quit(false) {
	SetExitKey(KEY_NULL);
	_camera.setKeymap(&_settings.keys);
	if (_gpuCompute) {
		_gpu = std::make_unique<GpuGravity>();
		if (!_gpu->isReady())
			_notes.push(Notifications::Level::Warning,
						"GPU gravity unavailable: " + _gpu->getError());
		_gpuHeat = std::make_unique<GpuHeat>();
		if (!_gpuHeat->isReady())
			_notes.push(Notifications::Level::Warning,
						"GPU heat unavailable: " + _gpuHeat->getError());
		_gpuFluids = std::make_unique<GpuFluids>();
		if (!_gpuFluids->isReady())
			_notes.push(Notifications::Level::Warning,
						"GPU fluid forces unavailable: " + _gpuFluids->getError());
	}
	buildWorldMenu();
	loadMaterials();
	loadReactions();
	_panel = std::make_unique<SettingsPanel>(
		_settings, _materials, *_reactions, _notes,
		SettingsPanel::Files{_settingsPath, _materialsPath, _reactionsPath},
		SettingsPanel::Actions{[this] { startWorld(); },
							   [this] {
								   if (_world) _world->wakeAll();
							   }});
	_palette = std::make_unique<MaterialPalette>(
		_materials, [this] { return _brush.getMaterial(); },
		[this](std::size_t index) {
			_brush.setMaterial(index);
			_settings.setChoice(*_settings.findEntry("brush", "tool"), 0);
		});
	_panel->load(true);
	_settings.addListener(
		[this](const Settings::Entry *entry) { settingChanged(entry); });
	applySettings();
	goToMainMenu();
}

App::~App() noexcept {
	if (!_panel->canAutosave()) return;
	std::string error;
	if (!_settings.save(_settingsPath, error))
		TraceLog(LOG_WARNING, "Settings not saved: %s", error.c_str());
}

App &App::applySettings() {
	SetTargetFPS(static_cast<int>(_settings.render.fpsLimit));
	_panel->setScale(_settings.render.uiScale);
	_mainMenu.setScale(_settings.render.uiScale);
	_pauseMenu.setScale(_settings.render.uiScale);
	return *this;
}

// Physics changes wake every sleeping particle so they react at once;
// render and UI changes leave the simulation alone.
App &App::settingChanged(const Settings::Entry *entry) {
	applySettings();
	if (!_world) return *this;
	const bool physics = entry == nullptr || entry->section == "time" ||
						 entry->section == "gravity" ||
						 entry->section == "atmosphere" ||
						 entry->section == "thermal";
	if (physics) _world->wakeAll();
	return *this;
}

App &App::loadMaterials() {
	const MaterialRegistry::LoadResult result = _materials.load(_materialsPath);
	if (result.created)
		_notes.push(Notifications::Level::Info,
					std::string("Wrote the default materials to ") +
						_materialsPath);
	if (result.usedDefaults)
		_notes.push(Notifications::Level::Error,
					std::string(_materialsPath) +
						" can't be used, running with the built-in materials");
	return pushWarnings("materials", result.warnings);
}

App &App::pushWarnings(const std::string			  &prefix,
					   const std::vector<std::string> &warnings) {
	constexpr std::size_t shown = 3;
	for (std::size_t i = 0; i < warnings.size(); ++i) {
		if (i < shown)
			_notes.push(Notifications::Level::Warning,
						prefix + ": " + warnings[i]);
		else
			TraceLog(LOG_WARNING, "%s: %s", prefix.c_str(),
					 warnings[i].c_str());
	}
	if (warnings.size() > shown)
		_notes.push(Notifications::Level::Warning,
					TextFormat("...and %zu more %s warnings (see log)",
							   warnings.size() - shown, prefix.c_str()));
	return *this;
}

App &App::loadReactions() {
	_reactions = std::make_unique<ReactionTable>(_materials);
	const ReactionTable::LoadResult result =
		_reactions->load(_reactionsPath, _materials);
	if (result.created)
		_notes.push(Notifications::Level::Info,
					std::string("Wrote the default reactions to ") +
						_reactionsPath);
	if (result.usedDefaults)
		_notes.push(Notifications::Level::Error,
					std::string(_reactionsPath) +
						" can't be used, running with the built-in reactions");
	return pushWarnings("reactions", result.warnings);
}

App &App::selectMaterialWithKeys() {
	constexpr int keys[] = {KEY_ONE, KEY_TWO,	KEY_THREE, KEY_FOUR, KEY_FIVE,
							KEY_SIX, KEY_SEVEN, KEY_EIGHT, KEY_NINE, KEY_ZERO};
	Settings::Entry *tool = _settings.findEntry("brush", "tool");
	for (std::size_t i = 0; i < std::size(keys) && i < _materials.size(); ++i)
		if (IsKeyPressed(keys[i])) {
			_brush.setMaterial(i);
			_settings.setChoice(*tool, 0);
		}
	const auto pick = [this, tool](Settings::BrushTool chosen) {
		const std::size_t value = static_cast<std::size_t>(chosen);
		_settings.setChoice(*tool, _settings.brush.tool == value ? 0 : value);
	};
	using A = Keymap::Action;
	if (_settings.keys.pressed(A::Heat)) pick(Settings::BrushTool::Heat);
	if (_settings.keys.pressed(A::Cool)) pick(Settings::BrushTool::Cool);
	if (_settings.keys.pressed(A::Inspect)) pick(Settings::BrushTool::Inspect);
	return *this;
}

App &App::placePalette() {
	const raylib::Vector2 size = _palette->getSize();
	const float bar = _settings.debug.statusBar ? Hud::barHeight : 0.0f;
	_palette->setPosition(raylib::Vector2(
		std::floor((GetScreenWidth() - size.x) / 2),
		GetScreenHeight() - bar - size.y - _paletteMargin));
	return *this;
}

// Right click (not a drag, which pans) on the world: attractors.
App &App::buildWorldMenu() {
	_worldMenu.addItem("Place attractor here", [this] {
		if (!_world) return;
		_world->addAttractor(_menuAt.x, _menuAt.y,
							 _settings.gravity.attractorMass);
		_notes.push(Notifications::Level::Info,
					TextFormat("Attractor placed (mass %.0f)",
							   _settings.gravity.attractorMass));
	});
	_worldMenu.addItem("Remove attractor here", [this] {
		if (_world && !_world->removeAttractorNear(_menuAt.x, _menuAt.y,
												   _attractorPickRadius))
			_notes.push(Notifications::Level::Warning,
						"No attractor near the click");
	});
	_worldMenu.addItem("Remove all attractors", [this] {
		if (_world) _world->clearAttractors();
	});
	return *this;
}

bool App::updateWorldMenu(bool mouseOverUI) {
	const raylib::Vector2 mouse = GetMousePosition();
	const bool			  overMenu = _worldMenu.update(mouse, _focus);
	if (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT) && !mouseOverUI && !overMenu) {
		_rightClicking = true;
		_rightPress = mouse;
	}
	if (_rightClicking && IsMouseButtonReleased(MOUSE_BUTTON_RIGHT)) {
		_rightClicking = false;
		if (_rightPress.Distance(mouse) <= _clickMaxDrag) {
			_menuAt = _camera.toWorld(mouse);
			_worldMenu.open(mouse);
		}
	}
	return overMenu;
}

App &App::startWorld() {
	_focus.releaseAll();
	_worldMenu.close();
	_follow = false;
	_world.reset();
	applyScenarioGravity();
	_world.reset();
	_world = std::make_unique<World>(_settings.world, _materials,
									 _reactions.get());
	if (_gpu && _gpu->isReady()) _world->setFieldEvaluator(_gpu.get());
	if (_gpuHeat && _gpuHeat->isReady())
		_world->setHeatEvaluator(_gpuHeat.get());
	if (_gpuFluids && _gpuFluids->isReady())
		_world->setFluidEvaluator(_gpuFluids.get());
	_clock.reset();
	_clock.setPaused(false);
	_camera.fitTo(_world->getStartArea());
	_scene = Scene::Simulation;
	_pauseOpen = false;
	_panel->setWorldActive(true).setVisible(true);
	return *this;
}

App &App::goToMainMenu() {
	_focus.releaseAll();
	_worldMenu.close();
	_world.reset();
	_scene = Scene::MainMenu;
	_pauseOpen = false;
	_panel->setWorldActive(false).setVisible(false);
	_mainMenu.show();
	return *this;
}

App &App::openPauseMenu() {
	_focus.releaseAll();
	_pauseOpen = true;
	_pausedBeforeMenu = _clock.isPaused();
	_clock.setPaused(true);
	_pauseMenu.show();
	return *this;
}

App &App::closePauseMenu() {
	_focus.releaseAll();
	_pauseOpen = false;
	_clock.setPaused(_pausedBeforeMenu);
	return *this;
}

// Keys belong to a slider while its value is being typed.
App &App::handleShortcuts() {
	using A = Keymap::Action;
	const Keymap &keys = _settings.keys;
	if (_focus.isKeyboardCaptured()) return *this;
	if (keys.pressed(A::Overlay))
		_settings.debug.overlay = !_settings.debug.overlay;
	if (keys.pressed(A::Settings)) _panel->toggle();
	if (keys.pressed(A::Help)) _showHelp = !_showHelp;
	if (keys.pressed(A::QuickLoad)) loadWorld(_quickSavePath);
	if (_scene != Scene::Simulation) return *this;
	if (keys.pressed(A::Menu)) {
		if (_showHelp)
			_showHelp = false;
		else if (_pauseOpen)
			closePauseMenu();
		else
			openPauseMenu();
	}
	if (_pauseOpen) return *this;
	if (keys.pressed(A::Pause)) _clock.setPaused(!_clock.isPaused());
	if (keys.pressed(A::Step)) _clock.requestStep();
	if (keys.pressed(A::QuickSave)) saveWorld(_quickSavePath);
	if (keys.pressed(A::Follow)) {
		_follow = !_follow;
		if (_follow && _world && _world->getTracked() == nullptr)
			_notes.push(Notifications::Level::Info,
						"Nothing to follow: pick a particle with the inspect "
						"tool (" + keys.spec(A::Inspect) + ")");
	}
	if (keys.pressed(A::Undo) && _world) {
		if (_world->undo())
			_notes.push(Notifications::Level::Info,
						TextFormat("Undone (%zu more)", _world->getUndoDepth()));
		else
			_notes.push(Notifications::Level::Info, "Nothing to undo");
	}
	selectMaterialWithKeys();
	return *this;
}

// The presets that need a particular gravity set it, and say so.
App &App::applyScenarioGravity() {
	using P = Settings::Preset;
	const P preset = _settings.world.getPreset();
	if (preset == P::Empty || preset == P::FlatGround) return *this;
	// The liquid and gas scenes are made to show the Forces model.
	const bool fluidScene =
		preset == P::DamBreak || preset == P::UTube || preset == P::GasChamber;
	if (fluidScene && _settings.fluids.getModel() != Settings::FluidModel::Forces) {
		_settings.setChoice(*_settings.findEntry("fluids", "model"), 1);
		_notes.push(Notifications::Level::Info, "Fluid model: Forces for this preset");
	}
	const bool nbody = preset == P::Planet || preset == P::Binary;
	const bool bodies = preset != P::Binary || _settings.gravity.bodyMotion;
	if (_settings.gravity.nbody == nbody && _settings.gravity.uniform == !nbody &&
		bodies)
		return *this;
	_settings.setToggle(*_settings.findEntry("gravity", "nbody"), nbody);
	_settings.setToggle(*_settings.findEntry("gravity", "uniform"), !nbody);
	if (preset == P::Binary)
		_settings.setToggle(*_settings.findEntry("gravity", "bodyMotion"), true);
	_notes.push(Notifications::Level::Info,
				preset == P::Binary
					? "Binary: n-body gravity and body motion on, uniform off"
				: nbody ? "Planet: n-body gravity on, uniform gravity off"
						: "Uniform gravity on, n-body gravity off for this preset");
	return *this;
}

// Physics sections travel with the world; render, brush, debug and keys
// stay the viewer's own.
static const std::vector<std::string> worldSections = {
	"time", "world", "gravity", "atmosphere", "thermal", "fluids"};

App &App::saveWorld(const std::string &path) {
	if (!_world) return *this;
	std::string error;
	if (_world->save(path, _settings.dumpText(worldSections), error))
		_notes.push(Notifications::Level::Info,
					TextFormat("Saved %zu particles to %s",
							   _world->getParticleCount(), path.c_str()));
	else
		_notes.push(Notifications::Level::Error, "Save failed: " + error);
	return *this;
}

App &App::loadWorld(const std::string &path) {
	World::SavedWorld saved;
	std::string		  error;
	if (!World::readFile(path, saved, error)) {
		_notes.push(Notifications::Level::Error,
					"Can't load " + path + ": " + error);
		return *this;
	}
	_focus.releaseAll();
	_worldMenu.close();
	_world.reset();
	const Settings::LoadResult settings =
		_settings.loadText(saved.settings, worldSections);
	pushWarnings("world file settings", settings.warnings);
	Settings::World config = _settings.world;
	config.preset = static_cast<std::size_t>(Settings::Preset::Empty);
	config.maxParticles = std::max(
		config.maxParticles, static_cast<float>(saved.particles.size()));
	_world = std::make_unique<World>(config, _materials, _reactions.get());
	if (_gpu && _gpu->isReady()) _world->setFieldEvaluator(_gpu.get());
	if (_gpuHeat && _gpuHeat->isReady())
		_world->setHeatEvaluator(_gpuHeat.get());
	if (_gpuFluids && _gpuFluids->isReady())
		_world->setFluidEvaluator(_gpuFluids.get());
	const World::RestoreResult result = _world->restore(saved);
	for (const std::string &name : result.missingMaterials)
		_notes.push(Notifications::Level::Warning,
					"No material called \"" + name + "\" here");
	if (result.unknownMaterial + result.dropped > 0)
		_notes.push(Notifications::Level::Warning,
					TextFormat("%zu particles couldn't be placed",
							   result.unknownMaterial + result.dropped));
	_clock.reset();
	_clock.setPaused(true);
	_camera.fitTo(_world->getStartArea());
	_scene = Scene::Simulation;
	_pauseOpen = false;
	_follow = false;
	_panel->setWorldActive(true);
	_notes.push(Notifications::Level::Info,
				TextFormat("Loaded %zu particles from %s (paused)",
						   result.restored, path.c_str()));
	return *this;
}

App &App::loadLatestWorld() {
	std::error_code			 code;
	std::filesystem::path	 latest;
	std::filesystem::file_time_type newest{};
	for (const auto &entry :
		 std::filesystem::directory_iterator(_savesDir, code)) {
		if (entry.path().extension() != ".gsnd") continue;
		const auto time = entry.last_write_time(code);
		if (latest.empty() || time > newest) {
			latest = entry.path();
			newest = time;
		}
	}
	if (latest.empty()) {
		_notes.push(Notifications::Level::Info,
					std::string("No saved worlds in ") + _savesDir +
						"/ yet (save from the pause menu, or drop a .gsnd "
						"file on the window)");
		return *this;
	}
	return loadWorld(latest.string());
}

App &App::loadDroppedFiles() {
	if (!IsFileDropped()) return *this;
	FilePathList files = LoadDroppedFiles();
	std::string	 path = files.count > 0 ? files.paths[0] : "";
	UnloadDroppedFiles(files);
	if (!path.empty()) loadWorld(path);
	return *this;
}

App &App::updateFrame() {
	PROFILE_ZONE("App::updateFrame");
	_notes.prune();
	loadDroppedFiles();
	bool mouseOverUI = _panel->update(_focus);
	if (_scene == Scene::MainMenu) {
		mouseOverUI = _mainMenu.update(_focus) || mouseOverUI;
		handleShortcuts();
		return *this;
	}
	if (_pauseOpen)
		mouseOverUI = _pauseMenu.update(_focus) || mouseOverUI;
	else
		mouseOverUI = updateWorldMenu(mouseOverUI) || mouseOverUI;
	if (!_pauseOpen)
		mouseOverUI =
			placePalette()._palette->update(GetMousePosition(), _focus) ||
			mouseOverUI;
	handleShortcuts();
	if (!_world) return *this;
	const bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
	_camera.update(mouseOverUI || _pauseOpen,
				   _focus.isKeyboardCaptured() || _pauseOpen, !ctrl);
	if (_follow)
		if (const Particle *tracked = _world->getTracked())
			_camera.centreOn(raylib::Vector2(tracked->x + tracked->offsetX,
											 tracked->y + tracked->offsetY));
	if (!_pauseOpen)
		_brush.update(*_world, _camera, _settings, mouseOverUI, _notes);
	World &world = *_world;
	_clock.advance(GetFrameTime(), _settings.time,
				   [&](float dt) { world.step(dt, _settings); });
	return *this;
}

App &App::drawFrame() {
	PROFILE_ZONE("App::drawFrame");
	BeginDrawing();
	ClearBackground(_background);
	if (_scene == Scene::Simulation && _world) {
		_camera.begin();
		_world->draw(_settings.render, _camera.getView(), _camera.getZoom());
		_world->drawGravity(_settings, _camera.getView(), _camera.getZoom());
		_world->drawForces(_settings.render, _camera.getView(),
						   _camera.getZoom());
		if (!_pauseOpen) _brush.drawPreview(_camera, _settings.brush);
		_camera.end();
		_hud.draw(Hud::Frame{*_world, _clock, _camera, _settings,
							 _brush.getMaterial(), _gpuCompute,
							 _gpu ? _gpu->getError() : std::string(),
							 _showHelp, _follow});
		if (!_pauseOpen) _palette->draw();
		if (!_pauseOpen) _worldMenu.draw();
		if (_pauseOpen) {
			DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(),
						  raylib::Color(0, 0, 0, 120));
			_pauseMenu.draw();
		}
	} else {
		_mainMenu.draw();
	}
	_panel->draw();
	_notes.draw();
	EndDrawing();
	PROFILE_FRAME();
	return *this;
}

App &App::run() {
	while (!_quit && !_window.ShouldClose()) {
		updateFrame();
		drawFrame();
	}
	return *this;
}

std::string_view App::className() const noexcept {
	return "App";
}
