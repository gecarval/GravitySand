#include "App.hpp"

#include "GLFunctions.hpp"

// GLFW is linked inside raylib.
extern "C" gl::Proc glfwGetProcAddress(const char *name);

App::App(raylib::Window &window)
	: _window(window),
	  _panel(_settings, _notes, _settingsPath, [this] { startWorld(); }),
	  _mainMenu(_settings,
				MainMenu::Actions{
					[this] { startWorld(); },
					[this] {
						_notes.push(Notifications::Level::Info,
									"Loading worlds isn't available yet");
					},
					[this] { _panel.toggle(); }, [this] { _quit = true; }}),
	  _pauseMenu(PauseMenu::Actions{[this] { closePauseMenu(); },
									[this] { _panel.toggle(); },
									[this] { goToMainMenu(); },
									[this] { _quit = true; }}),
	  _scene(Scene::MainMenu), _pauseOpen(false), _pausedBeforeMenu(false),
	  _gpuCompute(gl::load(glfwGetProcAddress)), _quit(false) {
	SetExitKey(KEY_NULL);
	_panel.load(true);
	_settings.addListener([this] { applySettings(); });
	applySettings();
	goToMainMenu();
}

App::~App() noexcept {
	if (!_panel.canAutosave()) return;
	std::string error;
	if (!_settings.save(_settingsPath, error))
		TraceLog(LOG_WARNING, "Settings not saved: %s", error.c_str());
}

App &App::applySettings() {
	SetTargetFPS(static_cast<int>(_settings.render.fpsLimit));
	_panel.setScale(_settings.render.uiScale);
	_mainMenu.setScale(_settings.render.uiScale);
	_pauseMenu.setScale(_settings.render.uiScale);
	return *this;
}

App &App::startWorld() {
	_focus.releaseAll();
	_world = std::make_unique<World>(_settings.world);
	_clock.reset();
	_clock.setPaused(false);
	_camera.fitTo(_world->getStartArea());
	_scene = Scene::Simulation;
	_pauseOpen = false;
	_panel.setWorldActive(true).setVisible(true);
	return *this;
}

App &App::goToMainMenu() {
	_focus.releaseAll();
	_world.reset();
	_scene = Scene::MainMenu;
	_pauseOpen = false;
	_panel.setWorldActive(false).setVisible(false);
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
	if (IsKeyPressed(KEY_TAB)) _panel.toggle();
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
	return *this;
}

App &App::updateFrame() {
	_notes.prune();
	bool mouseOverUI = _panel.update(_focus);
	if (_scene == Scene::MainMenu) {
		mouseOverUI = _mainMenu.update(_focus) || mouseOverUI;
		handleShortcuts();
		return *this;
	}
	if (_pauseOpen) mouseOverUI = _pauseMenu.update(_focus) || mouseOverUI;
	handleShortcuts();
	if (!_world) return *this;
	_camera.update(mouseOverUI || _pauseOpen,
				   _focus.isKeyboardCaptured() || _pauseOpen);
	World &world = *_world;
	_clock.advance(GetFrameTime(), _settings.time, [&](float dt) {
		world.step(dt, _settings.gravity, _settings.render.quadTree);
	});
	return *this;
}

App &App::drawFrame() {
	BeginDrawing();
	ClearBackground(_background);
	if (_scene == Scene::Simulation && _world) {
		_camera.begin();
		_world->draw(_settings.render, _camera.getView(), _camera.getZoom());
		_camera.end();
		_hud.draw(Hud::Frame{*_world, _clock, _camera, _settings, _gpuCompute});
		if (_pauseOpen) {
			DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(),
						  raylib::Color(0, 0, 0, 120));
			_pauseMenu.draw();
		}
	} else {
		_mainMenu.draw();
	}
	_panel.draw();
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
