#include "SettingsPanel.hpp"

#include "Checkbox.hpp"
#include "Dropdown.hpp"
#include "Slider.hpp"
#include "TabBar.hpp"

#include <algorithm>
#include <numeric>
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

SettingsPanel::SettingsPanel(Settings &settings, MaterialRegistry &materials,
							 ReactionTable &reactions, Notifications &notes, const Files &files,
							 const Actions &actions)
	: _settings(settings), _materials(materials), _reactions(reactions),
	  _notes(notes), _files(files), _actions(actions), _editedMaterial(0),
	  _editedReaction(0),
	  _panel("Settings (Tab)", raylib::Vector2(10, 10)), _applyWorld(nullptr),
	  _applyArmedUntil(0.0), _worldActive(false), _fileBroken(false) {
	std::vector<std::string> labels;
	for (const Settings::Section &section : _settings.getSections())
		labels.push_back(section.label);
	labels.push_back("Materials");
	labels.push_back("Reactions");
	constexpr float tabPadding = 14.0f;
	const float		width = std::accumulate(
		labels.begin(), labels.end(), 0.0f,
		[](float sum, const std::string &label) {
			return sum + MeasureText(label.c_str(), 14) + tabPadding;
		});
	_panel.add<TabBar>(labels, [this](std::size_t index) { showPage(index); },
					   raylib::Vector2(width, 26));
	_views.reserve(_settings.getSections().size());
	for (Settings::Section &section : _settings.getSections())
		buildPage(section);
	buildMaterialsPage();
	buildReactionsPage();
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
		Settings::Entry *seed = _settings.findEntry("world", "seed");
		_settings.setNumber(*seed, static_cast<float>(
									   std::random_device{}() %
									   static_cast<unsigned>(seed->max)));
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

Substance::Properties &SettingsPanel::edited() {
	return _materials.edit(_editedMaterial).editProperties();
}

SettingsPanel &SettingsPanel::materialSlider(FlexBox &page,
											 const std::string &label,
											 float min, float max, float step,
											 float Substance::Properties::*field) {
	page.add<Slider>(
		label, min, max, step, [this, field] { return edited().*field; },
		[this, field, min, max](float value) {
			edited().*field = std::clamp(value, min, max);
			if (_actions.materialsChanged) _actions.materialsChanged();
		});
	return *this;
}

SettingsPanel &SettingsPanel::materialToggle(FlexBox &page,
											 const std::string &label,
											 bool Substance::Properties::*field) {
	page.add<Checkbox>(
		label, [this, field] { return edited().*field; },
		[this, field](bool value) {
			edited().*field = value;
			if (_actions.materialsChanged) _actions.materialsChanged();
		});
	return *this;
}

// Live editing of the material numbers. Changes apply at once; Save writes
// them to materials.json, Revert reads the file back.
SettingsPanel &SettingsPanel::buildMaterialsPage() {
	FlexBox &page = _panel.add<FlexBox>("", raylib::Vector2::Zero(),
										FlexBox::Direction::Column, 0.0f);
	_pages.push_back(&page);
	std::vector<std::string> names;
	for (std::size_t i = 0; i < _materials.size(); ++i)
		names.push_back(_materials.at(i).getName());
	page.add<Dropdown>(
		"Material", names, [this] { return _editedMaterial; },
		[this](std::size_t index) { _editedMaterial = index; });
	using P = Substance::Properties;
	materialSlider(page, "Density", 0.0f, 10.0f, 0.0001f, &P::density);
	materialSlider(page, "Gravity scale", -2.0f, 2.0f, 0.05f, &P::gravityScale);
	materialSlider(page, "Drag", 0.0f, 20.0f, 0.1f, &P::drag);
	materialSlider(page, "Friction", 0.0f, 1.0f, 0.01f, &P::friction);
	materialSlider(page, "Restitution (bounce)", 0.0f, 1.0f, 0.01f,
				   &P::restitution);
	materialSlider(page, "Sideways drift", 0.0f, 1.0f, 0.01f, &P::drift);
	page.add<Slider>(
		"Fluidity (cells per tick)", 0.0f, 32.0f, 1.0f,
		[this] { return static_cast<float>(edited().fluidity); },
		[this](float value) {
			edited().fluidity = static_cast<int>(std::clamp(value, 0.0f, 32.0f));
			if (_actions.materialsChanged) _actions.materialsChanged();
		});
	materialSlider(page, "Band height (-1 = from density)", -1.0f, 1000.0f,
				   1.0f, &P::height);
	materialSlider(page, "Spawn temperature", -273.0f, 3000.0f, 1.0f,
				   &P::temperature);
	materialSlider(page, "Conductivity", 0.0f, 1.0f, 0.01f, &P::conductivity);
	materialSlider(page, "Heat capacity", 0.05f, 10.0f, 0.05f,
				   &P::heatCapacity);
	materialSlider(page, "Repulsion (forces)", 0.0f, 2000.0f, 1.0f,
				   &P::repulsion);
	materialSlider(page, "Cohesion (forces)", 0.0f, 500.0f, 0.5f,
				   &P::cohesion);
	materialSlider(page, "Cohesion range (cells)", 1.0f, 4.0f, 0.1f,
				   &P::range);
	materialSlider(page, "Viscosity (forces)", 0.0f, 1.0f, 0.01f,
				   &P::viscosity);
	// Mix exceptions: pick the other material, then 1 = mixes freely (no
	// exception), below 1 they keep apart (0: oil on water).
	page.add<Dropdown>(
		"Mix with", names, [this] { return _mixPartner; },
		[this](std::size_t index) { _mixPartner = index; });
	page.add<Slider>(
		"Mix with that material (1 = freely)", 0.0f, 1.0f, 0.05f,
		[this] { return _materials.mix(_editedMaterial, _mixPartner); },
		[this](float value) {
			_materials.setMix(_editedMaterial, _mixPartner, value);
			if (_actions.materialsChanged) _actions.materialsChanged();
		});
	materialSlider(page, "Colour variation", 0.0f, 0.5f, 0.01f, &P::shade);
	materialToggle(page, "Rigid (never moves)", &P::rigid);
	materialToggle(page, "Gas settles in a band", &P::band);
	materialToggle(page, "Heat source (holds its temperature)",
				   &P::heatSource);
	FlexBox &row = page.add<FlexBox>("", raylib::Vector2::Zero(),
									 FlexBox::Direction::Row, 0.0f);
	const raylib::Vector2 size(116, 28);
	row.add<Button>("Save to file", [this] {
		std::string error;
		if (_materials.save(_files.materials, error))
			_notes.push(Notifications::Level::Info,
						"Saved " + _files.materials);
		else
			_notes.push(Notifications::Level::Error, "Save failed: " + error);
	}, size);
	row.add<Button>("Revert to file", [this] {
		const MaterialRegistry::LoadResult result =
			_materials.revert(_files.materials);
		for (const std::string &warning : result.warnings)
			_notes.push(Notifications::Level::Warning, "materials: " + warning);
		if (result.warnings.empty())
			_notes.push(Notifications::Level::Info,
						"Reverted to " + _files.materials);
		if (_actions.materialsChanged) _actions.materialsChanged();
	}, size);
	return *this;
}

SettingsPanel &SettingsPanel::reactionSlider(
	FlexBox &page, const std::string &label, float min, float max, float step,
	float ReactionTable::Reaction::*field) {
	page.add<Slider>(
		label, min, max, step,
		[this, field] {
			return _editedReaction < _reactions.size()
					   ? _reactions.at(_editedReaction).*field
					   : 0.0f;
		},
		[this, field, min, max](float value) {
			if (_editedReaction < _reactions.size())
				_reactions.edit(_editedReaction).*field =
					std::clamp(value, min, max);
		});
	return *this;
}

// The rules from reactions.json: each can be switched off and its numbers
// edited live. Save writes them back; Revert reads the file again.
SettingsPanel &SettingsPanel::buildReactionsPage() {
	FlexBox &page = _panel.add<FlexBox>("", raylib::Vector2::Zero(),
										FlexBox::Direction::Column, 0.0f);
	_pages.push_back(&page);
	std::vector<std::string> names;
	for (std::size_t i = 0; i < _reactions.size(); ++i)
		names.push_back(_reactions.at(i).label);
	if (names.empty()) names.push_back("(no reactions)");
	page.add<Dropdown>(
		"Reaction", names, [this] { return _editedReaction; },
		[this](std::size_t index) { _editedReaction = index; });
	page.add<Checkbox>(
		"Enabled",
		[this] {
			return _editedReaction < _reactions.size() &&
				   _reactions.at(_editedReaction).enabled;
		},
		[this](bool value) {
			if (_editedReaction < _reactions.size())
				_reactions.edit(_editedReaction).enabled = value;
		});
	using R = ReactionTable::Reaction;
	reactionSlider(page, "Threshold (C, hot/cold rules)", -273.0f, 5000.0f,
				   1.0f, &R::threshold);
	reactionSlider(page, "Chance per tick", 0.0f, 1.0f, 0.0001f, &R::chance);
	reactionSlider(page, "Heat released (C, - absorbs)", -2000.0f, 2000.0f,
				   1.0f, &R::heat);
	reactionSlider(page, "Heat to the other particle (contact)", -2000.0f,
				   2000.0f, 1.0f, &R::otherHeat);
	reactionSlider(page, "Min height above ground (-1 = any)", -1.0f, 1000.0f,
				   1.0f, &R::minHeight);
	FlexBox &row = page.add<FlexBox>("", raylib::Vector2::Zero(),
									 FlexBox::Direction::Row, 0.0f);
	const raylib::Vector2 size(116, 28);
	row.add<Button>("Save to file", [this] {
		std::string error;
		if (_reactions.save(_files.reactions, _materials, error))
			_notes.push(Notifications::Level::Info,
						"Saved " + _files.reactions);
		else
			_notes.push(Notifications::Level::Error, "Save failed: " + error);
	}, size);
	row.add<Button>("Revert to file", [this] {
		const std::size_t			   before = _reactions.size();
		const ReactionTable::LoadResult result =
			_reactions.load(_files.reactions, _materials);
		for (const std::string &warning : result.warnings)
			_notes.push(Notifications::Level::Warning, "reactions: " + warning);
		if (_reactions.size() != before)
			_notes.push(Notifications::Level::Warning,
						"reactions: the number of rules changed, restart the "
						"game to see the new list here");
		if (_editedReaction >= _reactions.size()) _editedReaction = 0;
		if (result.warnings.empty())
			_notes.push(Notifications::Level::Info,
						"Reverted to " + _files.reactions);
	}, size);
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
		if (_actions.applyWorld) _actions.applyWorld();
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
	const Settings::LoadResult result = _settings.load(_files.settings);
	if (!result.found) {
		if (!quietWhenMissing)
			_notes.push(Notifications::Level::Warning,
						"No settings file at " + _files.settings);
		return *this;
	}
	_fileBroken = !result.parsed;
	if (_fileBroken) {
		_notes.push(Notifications::Level::Error,
					_files.settings + " is broken, using defaults (it won't be "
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
		_notes.push(Notifications::Level::Info, "Loaded " + _files.settings);
	return *this;
}

SettingsPanel &SettingsPanel::save() {
	std::string error;
	if (!_settings.save(_files.settings, error)) {
		_notes.push(Notifications::Level::Error, "Save failed: " + error);
		return *this;
	}
	_fileBroken = false;
	_notes.push(Notifications::Level::Info, "Saved " + _files.settings);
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
