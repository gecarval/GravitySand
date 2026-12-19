#ifndef MENUS_HPP
#define MENUS_HPP

#include "FlexBox.hpp"
#include "Focus.hpp"
#include "Object.hpp"
#include "Settings.hpp"
#include "SettingsPanel.hpp"

#include <functional>
#include <string_view>

class MainMenu : public Object {
  public:
	struct Actions {
		std::function<void()> startWorld;
		std::function<void()> loadWorld;
		std::function<void()> toggleSettings;
		std::function<void()> quit;
	};

  private:
	enum class Page { Home, NewWorld };

	FlexBox		_home;
	FlexBox		_newWorld;
	SectionView _worldView;
	Page		_page;

	static constexpr int   _titleSize = 48;
	static constexpr int   _subtitleSize = 16;
	static constexpr float _titleGap = 24.0f;

	MainMenu &showPage(Page page);
	FlexBox	 &current() noexcept;

  public:
	MainMenu(Settings &settings, const Actions &actions);
	MainMenu(MainMenu &&other) = delete;
	MainMenu(const MainMenu &other) = delete;
	MainMenu &operator=(MainMenu &&other) = delete;
	MainMenu &operator=(const MainMenu &other) = delete;
	~MainMenu() noexcept override = default;

	bool			update(Focus &focus);
	const MainMenu &draw() const;
	MainMenu	   &show();
	MainMenu	   &setScale(float scale);

	std::string_view className() const noexcept override;
};

class PauseMenu : public Object {
  public:
	struct Actions {
		std::function<void()> resume;
		std::function<void()> saveWorld;
		std::function<void()> toggleSettings;
		std::function<void()> mainMenu;
		std::function<void()> quit;
	};

  private:
	FlexBox _box;

  public:
	explicit PauseMenu(const Actions &actions);
	PauseMenu(PauseMenu &&other) = delete;
	PauseMenu(const PauseMenu &other) = delete;
	PauseMenu &operator=(PauseMenu &&other) = delete;
	PauseMenu &operator=(const PauseMenu &other) = delete;
	~PauseMenu() noexcept override = default;

	bool			 update(Focus &focus);
	const PauseMenu &draw() const;
	PauseMenu		&show();
	PauseMenu		&setScale(float scale);

	std::string_view className() const noexcept override;
};

#endif // MENUS_HPP
