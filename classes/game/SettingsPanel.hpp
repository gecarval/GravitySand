#ifndef SETTINGSPANEL_HPP
#define SETTINGSPANEL_HPP

#include "Button.hpp"
#include "FlexBox.hpp"
#include "Focus.hpp"
#include "MaterialRegistry.hpp"
#include "Notifications.hpp"
#include "ReactionTable.hpp"
#include "Object.hpp"
#include "Settings.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Widgets for one settings section, added to a page. Entries whose
// visibility depends on another value (Fixed vs Infinite) show and hide here.
class SectionView {
  private:
	struct Binding {
		UI					  *widget;
		const Settings::Entry *entry;
	};

	FlexBox				*_page;
	std::vector<Binding> _bindings;

  public:
	SectionView(FlexBox &page, Settings &settings, Settings::Section &section);

	bool refresh();
};

class SettingsPanel : public Object {
  public:
	struct Files {
		std::string settings;
		std::string materials;
		std::string reactions;
	};

	struct Actions {
		std::function<void()> applyWorld;
		std::function<void()> materialsChanged;
	};

  private:
	Settings				&_settings;
	MaterialRegistry		&_materials;
	ReactionTable			&_reactions;
	Notifications			&_notes;
	Files					 _files;
	Actions					 _actions;
	std::size_t				 _editedMaterial;
	std::size_t				 _mixPartner = 0;
	std::size_t				 _editedReaction;
	FlexBox					 _panel;
	std::vector<FlexBox *>	 _pages;
	std::vector<SectionView> _views;
	Button					*_applyWorld;
	double					 _applyArmedUntil;
	bool					 _worldActive;
	bool					 _fileBroken;

	static constexpr double		 _confirmSeconds = 3.0;
	static constexpr const char *_applyLabel = "Apply to world (restarts it)";
	static constexpr const char *_confirmLabel = "Click again to restart";

	SettingsPanel &showPage(std::size_t index);
	SettingsPanel &buildPage(Settings::Section &section);
	SettingsPanel &buildWorldExtras(FlexBox &page);
	SettingsPanel &buildFileButtons();
	SettingsPanel &buildMaterialsPage();
	SettingsPanel &buildReactionsPage();
	SettingsPanel &reactionSlider(FlexBox &page, const std::string &label,
								  float min, float max, float step,
								  float ReactionTable::Reaction::*field);
	SettingsPanel &materialSlider(FlexBox &page, const std::string &label,
								  float min, float max, float step,
								  float Substance::Properties::*field);
	SettingsPanel &materialToggle(FlexBox &page, const std::string &label,
								  bool Substance::Properties::*field);
	Substance::Properties &edited();
	SettingsPanel &armOrApply();
	SettingsPanel &disarmWhenExpired();

  public:
	SettingsPanel(Settings &settings, MaterialRegistry &materials,
				  ReactionTable &reactions, Notifications &notes, const Files &files,
				  const Actions &actions);
	SettingsPanel(SettingsPanel &&other) = delete;
	SettingsPanel(const SettingsPanel &other) = delete;
	SettingsPanel &operator=(SettingsPanel &&other) = delete;
	SettingsPanel &operator=(const SettingsPanel &other) = delete;
	~SettingsPanel() noexcept override = default;

	bool				 update(Focus &focus);
	const SettingsPanel &draw() const;

	SettingsPanel &load(bool quietWhenMissing);
	SettingsPanel &save();
	bool		   canAutosave() const noexcept;

	SettingsPanel &setWorldActive(bool active);
	SettingsPanel &setVisible(bool visible);
	SettingsPanel &toggle();
	SettingsPanel &setScale(float scale);
	bool		   isVisible() const noexcept;

	std::string_view className() const noexcept override;
};

#endif // SETTINGSPANEL_HPP
