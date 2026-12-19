#include "App.hpp"

#include "GLFunctions.hpp"
#include "Profiler.hpp"

#include <cmath>
#include <iterator>

// GLFW is linked inside raylib.
extern "C" gl::Proc glfwGetProcAddress(const char *name);

App::App(raylib::Window &window)
	: _window(window),
	  _mainMenu(_settings,
				MainMenu::Actions{
					[this] { startWorld(); },
					[this] {
						_notes.push(Notifications::Level::Info,
									"Loading worlds isn't available yet");
					},
					[this] { _panel->toggle(); }, [this] { _quit = true; }}),
	  _pauseMenu(PauseMenu::Actions{[this] { closePauseMenu(); },
									[this] { _panel->toggle(); },
									[this] { goToMainMenu(); },
									[this] { _quit = true; }}),
	  _menuAt(raylib::Vector2::Zero()), _rightPress(raylib::Vector2::Zero()),
	  _rightClicking(false), _scene(Scene::MainMenu), _pauseOpen(false),
	  _pausedBeforeMenu(false),
	  _gpuCompute(gl::load(glfwGetProcAddress)), _quit(false) {
	SetExitKey(KEY_NULL);
	if (_gpuCompute) {
		_gpu = std::make_unique<GpuGravity>();
		if (!_gpu->isReady())
			_notes.push(Notifications::Level::Warning,
						"GPU gravity unavailable: " + _gpu->getError());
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
	if (IsKeyPressed(KEY_H)) pick(Settings::BrushTool::Heat);
	if (IsKeyPressed(KEY_C)) pick(Settings::BrushTool::Cool);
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
	if (_settings.world.getPreset() == Settings::Preset::Planet &&
		!_settings.gravity.nbody)
		_notes.push(Notifications::Level::Info,
					"Planet preset: turn on N-body gravity (and off uniform) "
					"in the Gravity tab to hold it together");
	_world.reset();
	_world = std::make_unique<World>(_settings.world, _materials,
									 _reactions.get());
	if (_gpu && _gpu->isReady()) _world->setFieldEvaluator(_gpu.get());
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
	if (_focus.isKeyboardCaptured()) return *this;
	if (IsKeyPressed(KEY_F3))
		_settings.debug.overlay = !_settings.debug.overlay;
	if (IsKeyPressed(KEY_TAB)) _panel->toggle();
	if (_scene != Scene::Simulation) return *this;
	if (IsKeyPressed(KEY_ESCAPE)) {
		if (_pauseOpen)
			closePauseMenu();
		else
			openPauseMenu();
	}
	if (_pauseOpen) return *this;
	if (IsKeyPressed(KEY_SPACE)) _clock.setPaused(!_clock.isPaused());
	if (IsKeyPressed(KEY_PERIOD)) _clock.requestStep();
	selectMaterialWithKeys();
	return *this;
}

App &App::updateFrame() {
	PROFILE_ZONE("App::updateFrame");
	_notes.prune();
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
		if (!_pauseOpen) _brush.drawPreview(_camera, _settings.brush);
		_camera.end();
		_hud.draw(Hud::Frame{*_world, _clock, _camera, _settings,
							 _brush.getMaterial(), _gpuCompute,
							 _gpu ? _gpu->getError() : std::string()});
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
