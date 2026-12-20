#ifndef APP_HPP
#define APP_HPP

#include "Brush.hpp"
#include "CameraController.hpp"
#include "ContextMenu.hpp"
#include "Focus.hpp"
#include "GpuGravity.hpp"
#include "GpuFluids.hpp"
#include "GpuHeat.hpp"
#include "Hud.hpp"
#include "MaterialPalette.hpp"
#include "MaterialRegistry.hpp"
#include "Menus.hpp"
#include "Notifications.hpp"
#include "ReactionTable.hpp"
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
	MaterialRegistry	   _materials;
	std::unique_ptr<ReactionTable> _reactions;
	Brush				   _brush;
	std::unique_ptr<World> _world;
	std::unique_ptr<GpuGravity> _gpu;
	std::unique_ptr<GpuHeat>	_gpuHeat;
	std::unique_ptr<GpuFluids>	_gpuFluids;
	std::unique_ptr<SettingsPanel> _panel;
	MainMenu			   _mainMenu;
	PauseMenu			   _pauseMenu;
	std::unique_ptr<MaterialPalette> _palette;
	ContextMenu			   _worldMenu;
	raylib::Vector2		   _menuAt;
	raylib::Vector2		   _rightPress;
	bool				   _rightClicking;
	bool				   _showHelp;
	bool				   _follow;
	Scene				   _scene;
	bool				   _pauseOpen;
	bool				   _pausedBeforeMenu;
	bool				   _gpuCompute;
	bool				   _quit;

	static constexpr const char *_settingsPath = "config/settings.json";
	static constexpr const char *_materialsPath = "config/materials.json";
	static constexpr const char *_reactionsPath = "config/reactions.json";
	static constexpr const char *_savesDir = "saves";
	static constexpr const char *_quickSavePath = "saves/quicksave.gsnd";
	static constexpr float		 _paletteMargin = 8.0f;
	static constexpr float		 _clickMaxDrag = 5.0f;
	static constexpr float		 _attractorPickRadius = 20.0f;
	static constexpr raylib::Color _background = raylib::Color(3, 3, 10, 255);

	App &applySettings();
	App &settingChanged(const Settings::Entry *entry);
	App &loadMaterials();
	App &loadReactions();
	App &pushWarnings(const std::string &prefix,
					  const std::vector<std::string> &warnings);
	App &selectMaterialWithKeys();
	App &placePalette();
	App &startWorld();
	App &goToMainMenu();
	App &openPauseMenu();
	App &closePauseMenu();
	App &handleShortcuts();
	App &buildWorldMenu();
	App &applyScenarioGravity();
	App &saveWorld(const std::string &path);
	App &loadWorld(const std::string &path);
	App &loadLatestWorld();
	App &loadDroppedFiles();
	bool updateWorldMenu(bool mouseOverUI);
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
