#ifndef APP_HPP
#define APP_HPP

#include "CameraController.hpp"
#include "Focus.hpp"
#include "Hud.hpp"
#include "Menus.hpp"
#include "Notifications.hpp"
#include "Object.hpp"
#include "Settings.hpp"
#include "SettingsPanel.hpp"
#include "SimClock.hpp"
#include "Window.hpp"
#include "World.hpp"

#include <memory>
#include <string_view>

class App : public Object {
  private:
	enum class Scene { MainMenu, Simulation };

	raylib::Window		  &_window;
	Settings			   _settings;
	Notifications		   _notes;
	Focus				   _focus;
	CameraController	   _camera;
	SimClock			   _clock;
	Hud					   _hud;
	std::unique_ptr<World> _world;
	SettingsPanel		   _panel;
	MainMenu			   _mainMenu;
	PauseMenu			   _pauseMenu;
	Scene				   _scene;
	bool				   _pauseOpen;
	bool				   _pausedBeforeMenu;
	bool				   _gpuCompute;
	bool				   _quit;

	static constexpr const char *_settingsPath = "config/settings.json";
	static constexpr raylib::Color _background = raylib::Color(0, 0, 24, 255);

	App &applySettings();
	App &startWorld();
	App &goToMainMenu();
	App &openPauseMenu();
	App &closePauseMenu();
	App &handleShortcuts();
	App &updateFrame();
	App &drawFrame();

  public:
	explicit App(raylib::Window &window);
	App(App &&other) = delete;
	App(const App &other) = delete;
	App &operator=(App &&other) = delete;
	App &operator=(const App &other) = delete;
	~App() noexcept override;

	App &run();

	std::string_view className() const noexcept override;
};

#endif // APP_HPP
