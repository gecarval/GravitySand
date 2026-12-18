#include "SettingsPanel.hpp"

#include "Checkbox.hpp"
#include "Dropdown.hpp"
#include "Slider.hpp"
#include "TabBar.hpp"

#include <random>

SectionView::SectionView(FlexBox &page, Settings &settings,
						 Settings::Section &section)
	: _page(&page) {
	for (Settings::Entry &entry : section.entries) {
		Settings::Entry *bound = &entry;
		UI				*widget = nullptr;
		switch (entry.kind) {
		case Settings::Entry::Kind::Number:
			widget = &page.add<Slider>(
				entry.label, entry.min, entry.max, entry.step,
				[bound] { return *bound->number; },
				[&settings, bound](float value) {
					settings.setNumber(*bound, value);
				});
			break;
		case Settings::Entry::Kind::Toggle:
			widget = &page.add<Checkbox>(
				entry.label, [bound] { return *bound->toggle; },
				[&settings, bound](bool value) {
					settings.setToggle(*bound, value);
				});
			break;
		case Settings::Entry::Kind::Choice:
			widget = &page.add<Dropdown>(
				entry.label, entry.options, [bound] { return *bound->choice; },
				[&settings, bound](std::size_t value) {
					settings.setChoice(*bound, value);
				});
			break;
		}
		_bindings.push_back(Binding{widget, bound});
	}
	refresh();
}

bool SectionView::refresh() {
	bool changed = false;
	for (const Binding &binding : _bindings) {
		const bool visible = binding.entry->isVisible();
		if (binding.widget->isVisible() == visible) continue;
		binding.widget->setVisible(visible);
		changed = true;
	}
	if (changed) _page->layout();
	return changed;
}

SettingsPanel::SettingsPanel(Settings &settings, Notifications &notes,
							 const std::string			 &path,
							 const std::function<void()> &onApplyWorld)
	: _settings(settings), _notes(notes), _path(path),
	  _onApplyWorld(onApplyWorld),
	  _panel("Settings (Tab)", raylib::Vector2(10, 10)), _applyWorld(nullptr),
	  _applyArmedUntil(0.0), _worldActive(false), _fileBroken(false) {
	std::vector<std::string> labels;
	for (const Settings::Section &section : _settings.getSections())
		labels.push_back(section.label);
	_panel.add<TabBar>(labels, [this](std::size_t index) { showPage(index); },
					   raylib::Vector2(300, 26));
	_views.reserve(_settings.getSections().size());
	for (Settings::Section &section : _settings.getSections())
		buildPage(section);
	buildFileButtons();
	setWorldActive(false);
	showPage(0);
}

SettingsPanel &SettingsPanel::buildPage(Settings::Section &section) {
	FlexBox &page = _panel.add<FlexBox>("", raylib::Vector2::Zero(),
										FlexBox::Direction::Column, 0.0f);
	_pages.push_back(&page);
	_views.emplace_back(page, _settings, section);
	if (section.key == "world") buildWorldExtras(page);
	page.add<Button>("Reset " + section.label + " to defaults",
					 [this, &section] { _settings.reset(section); });
	return *this;
}

SettingsPanel &SettingsPanel::buildWorldExtras(FlexBox &page) {
	page.add<Button>("Random seed", [this] {
		Settings::Section *world = _settings.findSection("world");
		for (Settings::Entry &entry : world->entries)
			if (entry.key == "seed")
				_settings.setNumber(entry, static_cast<float>(
											   std::random_device{}() %
											   static_cast<unsigned>(entry.max)));
	});
	_applyWorld = &page.add<Button>(_applyLabel, [this] { armOrApply(); });
	return *this;
}

SettingsPanel &SettingsPanel::buildFileButtons() {
	FlexBox &row = _panel.add<FlexBox>("", raylib::Vector2::Zero(),
									   FlexBox::Direction::Row, 0.0f);
	const raylib::Vector2 size(146, 28);
	row.add<Button>("Save settings", [this] { save(); }, size);
	row.add<Button>("Load settings", [this] { load(false); }, size);
	return *this;
}

SettingsPanel &SettingsPanel::showPage(std::size_t index) {
	for (std::size_t i = 0; i < _pages.size(); ++i)
		_pages[i]->setVisible(i == index);
	_panel.layout();
	return *this;
}

// Restarting wipes the world, so it takes two clicks.
SettingsPanel &SettingsPanel::armOrApply() {
	if (GetTime() < _applyArmedUntil) {
		_applyArmedUntil = 0.0;
		_applyWorld->setLabel(_applyLabel);
		if (_onApplyWorld) _onApplyWorld();
		return *this;
	}
	_applyArmedUntil = GetTime() + _confirmSeconds;
	_applyWorld->setLabel(_confirmLabel);
	return *this;
}

SettingsPanel &SettingsPanel::disarmWhenExpired() {
	if (_applyArmedUntil != 0.0 && GetTime() >= _applyArmedUntil) {
		_applyArmedUntil = 0.0;
		_applyWorld->setLabel(_applyLabel);
	}
	return *this;
}

bool SettingsPanel::update(Focus &focus) {
	disarmWhenExpired();
	bool changed = false;
	for (SectionView &view : _views) changed = view.refresh() || changed;
	if (changed) _panel.layout();
	return _panel.update(GetMousePosition(), focus);
}

const SettingsPanel &SettingsPanel::draw() const {
	_panel.draw();
	_panel.drawOverlay();
	return *this;
}

SettingsPanel &SettingsPanel::load(bool quietWhenMissing) {
	const Settings::LoadResult result = _settings.load(_path);
	if (!result.found) {
		if (!quietWhenMissing)
			_notes.push(Notifications::Level::Warning,
						"No settings file at " + _path);
		return *this;
	}
	_fileBroken = !result.parsed;
	if (_fileBroken) {
		_notes.push(Notifications::Level::Error,
					_path + " is broken, using defaults (it won't be "
							"overwritten until you save)");
		_notes.push(Notifications::Level::Error, result.warnings.front());
		return *this;
	}
	constexpr std::size_t shown = 3;
	for (std::size_t i = 0; i < result.warnings.size() && i < shown; ++i)
		_notes.push(Notifications::Level::Warning, result.warnings[i]);
	if (result.warnings.size() > shown)
		_notes.push(Notifications::Level::Warning,
					TextFormat("...and %zu more settings warnings (see log)",
							   result.warnings.size() - shown));
	for (std::size_t i = shown; i < result.warnings.size(); ++i)
		TraceLog(LOG_WARNING, "%s", result.warnings[i].c_str());
	if (!quietWhenMissing)
		_notes.push(Notifications::Level::Info, "Loaded " + _path);
	return *this;
}

SettingsPanel &SettingsPanel::save() {
	std::string error;
	if (!_settings.save(_path, error)) {
		_notes.push(Notifications::Level::Error, "Save failed: " + error);
		return *this;
	}
	_fileBroken = false;
	_notes.push(Notifications::Level::Info, "Saved " + _path);
	return *this;
}

bool SettingsPanel::canAutosave() const noexcept {
	return !_fileBroken;
}

SettingsPanel &SettingsPanel::setWorldActive(bool active) {
	_worldActive = active;
	_applyWorld->setVisible(active);
	for (FlexBox *page : _pages) page->layout();
	_panel.layout();
	return *this;
}

SettingsPanel &SettingsPanel::setVisible(bool visible) {
	_panel.setVisible(visible);
	return *this;
}

SettingsPanel &SettingsPanel::toggle() {
	return setVisible(!_panel.isVisible());
}

SettingsPanel &SettingsPanel::setScale(float scale) {
	_panel.setScale(scale);
	return *this;
}

bool SettingsPanel::isVisible() const noexcept {
	return _panel.isVisible();
}

std::string_view SettingsPanel::className() const noexcept {
	return "SettingsPanel";
}
