#include "Menus.hpp"

#include "Button.hpp"

static FlexBox &centre(FlexBox &box) {
	const raylib::Vector2 screen(static_cast<float>(GetScreenWidth()),
								 static_cast<float>(GetScreenHeight()));
	box.setPosition((screen - box.getSize() * box.getScale()) * 0.5f);
	return box;
}

static Settings::Section &worldSection(Settings &settings) {
	return *settings.findSection("world");
}

MainMenu::MainMenu(Settings &settings, const Actions &actions)
	: _home("Gravity Sand", raylib::Vector2::Zero()),
	  _newWorld("New world", raylib::Vector2::Zero()),
	  _worldView(_newWorld, settings, worldSection(settings)),
	  _page(Page::Home) {
	_home.add<Button>("New world", [this] { showPage(Page::NewWorld); });
	_home.add<Button>("Load world", actions.loadWorld);
	_home.add<Button>("Settings", actions.toggleSettings);
	_home.add<Button>("Quit", actions.quit);

	_newWorld.add<Button>("Start", actions.startWorld);
	_newWorld.add<Button>("Back", [this] { showPage(Page::Home); });
	showPage(Page::Home);
}

FlexBox &MainMenu::current() noexcept {
	return _page == Page::Home ? _home : _newWorld;
}

MainMenu &MainMenu::showPage(Page page) {
	_page = page;
	_home.setVisible(page == Page::Home);
	_newWorld.setVisible(page == Page::NewWorld);
	centre(current());
	return *this;
}

MainMenu &MainMenu::show() {
	return showPage(Page::Home);
}

bool MainMenu::update(Focus &focus) {
	if (_page == Page::NewWorld && _worldView.refresh()) _newWorld.layout();
	return current().update(GetMousePosition(), focus);
}

const MainMenu &MainMenu::draw() const {
	const FlexBox &box = _page == Page::Home ? _home : _newWorld;
	const char	  *title = "GRAVITY SAND";
	const char	  *subtitle = "falling sand under real gravity";
	const int	   titleWidth = MeasureText(title, _titleSize);
	const int	   subtitleWidth = MeasureText(subtitle, _subtitleSize);
	const float	   bottom = box.getPosition().y - _titleGap;
	const int	   centreX = GetScreenWidth() / 2;
	if (bottom - _titleSize - _subtitleSize - 8 > 0) {
		DrawText(title, centreX - titleWidth / 2,
				 static_cast<int>(bottom - _subtitleSize - 8 - _titleSize),
				 _titleSize, raylib::Color(0xC2, 0xB2, 0x80, 0xFF));
		DrawText(subtitle, centreX - subtitleWidth / 2,
				 static_cast<int>(bottom - _subtitleSize), _subtitleSize,
				 raylib::Color(150, 150, 165, 255));
	}
	box.draw();
	box.drawOverlay();
	return *this;
}

MainMenu &MainMenu::setScale(float scale) {
	_home.setScale(scale);
	_newWorld.setScale(scale);
	centre(current());
	return *this;
}

std::string_view MainMenu::className() const noexcept {
	return "MainMenu";
}

PauseMenu::PauseMenu(const Actions &actions)
	: _box("Paused (Esc)", raylib::Vector2::Zero()) {
	_box.add<Button>("Resume", actions.resume);
	_box.add<Button>("Save world", actions.saveWorld);
	_box.add<Button>("Settings", actions.toggleSettings);
	_box.add<Button>("Back to main menu", actions.mainMenu);
	_box.add<Button>("Quit", actions.quit);
}

bool PauseMenu::update(Focus &focus) {
	return _box.update(GetMousePosition(), focus);
}

const PauseMenu &PauseMenu::draw() const {
	_box.draw();
	_box.drawOverlay();
	return *this;
}

PauseMenu &PauseMenu::show() {
	centre(_box);
	return *this;
}

PauseMenu &PauseMenu::setScale(float scale) {
	_box.setScale(scale);
	return *this;
}

std::string_view PauseMenu::className() const noexcept {
	return "PauseMenu";
}
