#include "App.hpp"

#include "GLFunctions.hpp"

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
	  _scene(Scene::MainMenu), _pauseOpen(false), _pausedBeforeMenu(false),
	  _gpuCompute(gl::load(glfwGetProcAddress)), _quit(false) {
	SetExitKey(KEY_NULL);
	loadMaterials();
	_panel = std::make_unique<SettingsPanel>(
		_settings, _materials, _notes,
		SettingsPanel::Files{_settingsPath, _materialsPath},
		SettingsPanel::Actions{[this] { startWorld(); },
							   [this] {
								   if (_world) _world->wakeAll();
							   }});
	_palette = std::make_unique<MaterialPalette>(
		_materials, [this] { return _brush.getMaterial(); },
		[this](std::size_t index) { _brush.setMaterial(index); });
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
						 entry->section == "atmosphere";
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
	constexpr std::size_t shown = 3;
	for (std::size_t i = 0; i < result.warnings.size(); ++i) {
		if (i < shown)
			_notes.push(Notifications::Level::Warning,
						"materials: " + result.warnings[i]);
		else
			TraceLog(LOG_WARNING, "materials: %s", result.warnings[i].c_str());
	}
	if (result.warnings.size() > shown)
		_notes.push(Notifications::Level::Warning,
					TextFormat("...and %zu more material warnings (see log)",
							   result.warnings.size() - shown));
	return *this;
}

App &App::selectMaterialWithKeys() {
	constexpr int keys[] = {KEY_ONE, KEY_TWO,	KEY_THREE, KEY_FOUR, KEY_FIVE,
							KEY_SIX, KEY_SEVEN, KEY_EIGHT, KEY_NINE, KEY_ZERO};
	for (std::size_t i = 0; i < std::size(keys) && i < _materials.size(); ++i)
		if (IsKeyPressed(keys[i])) _brush.setMaterial(i);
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

App &App::startWorld() {
	_focus.releaseAll();
	_world.reset();
	_world = std::make_unique<World>(_settings.world, _materials);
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
	BeginDrawing();
	ClearBackground(_background);
	if (_scene == Scene::Simulation && _world) {
		_camera.begin();
		_world->draw(_settings.render, _camera.getView(), _camera.getZoom());
		if (!_pauseOpen) _brush.drawPreview(_camera, _settings.brush);
		_camera.end();
		_hud.draw(Hud::Frame{*_world, _clock, _camera, _settings,
							 _brush.getMaterial(), _gpuCompute});
		if (!_pauseOpen) _palette->draw();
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
