#include "Keymap.hpp"

#include "raylib.h"

#include <algorithm>
#include <cctype>

namespace {

struct Info {
	const char *key;
	const char *label;
	const char *spec;
};

// Settings key, help text and default binding, in Action order.
constexpr Info infos[Keymap::count] = {
	{"pause", "Pause / resume", "SPACE"},
	{"step", "Step one tick", "PERIOD"},
	{"settings", "Settings panel", "TAB"},
	{"overlay", "Debug overlay", "F3"},
	{"help", "This help", "F1"},
	{"menu", "Pause menu", "ESCAPE"},
	{"heat", "Heat tool", "H"},
	{"cool", "Cool tool", "C"},
	{"inspect", "Inspect tool (click a particle)", "I"},
	{"follow", "Camera follows the inspected particle", "F"},
	{"undo", "Undo the last brush stroke", "CTRL+Z"},
	{"quickSave", "Quick save", "F5"},
	{"quickLoad", "Quick load", "F9"},
	{"panUp", "Pan up", "W"},
	{"panDown", "Pan down", "S"},
	{"panLeft", "Pan left", "A"},
	{"panRight", "Pan right", "D"},
	{"zoomIn", "Zoom in", "E"},
	{"zoomOut", "Zoom out", "Q"},
};

struct Name {
	const char *name;
	int			key;
};

constexpr Name names[] = {
	{"SPACE", KEY_SPACE},		 {"PERIOD", KEY_PERIOD},
	{"COMMA", KEY_COMMA},		 {"MINUS", KEY_MINUS},
	{"EQUAL", KEY_EQUAL},		 {"SLASH", KEY_SLASH},
	{"GRAVE", KEY_GRAVE},		 {"SEMICOLON", KEY_SEMICOLON},
	{"APOSTROPHE", KEY_APOSTROPHE}, {"LEFT_BRACKET", KEY_LEFT_BRACKET},
	{"RIGHT_BRACKET", KEY_RIGHT_BRACKET}, {"BACKSLASH", KEY_BACKSLASH},
	{"TAB", KEY_TAB},			 {"ESCAPE", KEY_ESCAPE},
	{"ENTER", KEY_ENTER},		 {"BACKSPACE", KEY_BACKSPACE},
	{"INSERT", KEY_INSERT},		 {"DELETE", KEY_DELETE},
	{"HOME", KEY_HOME},			 {"END", KEY_END},
	{"PAGE_UP", KEY_PAGE_UP},	 {"PAGE_DOWN", KEY_PAGE_DOWN},
	{"UP", KEY_UP},				 {"DOWN", KEY_DOWN},
	{"LEFT", KEY_LEFT},			 {"RIGHT", KEY_RIGHT},
	{"KP_ADD", KEY_KP_ADD},		 {"KP_SUBTRACT", KEY_KP_SUBTRACT},
};

int keyFromName(const std::string &name) {
	if (name.size() == 1 && name[0] >= 'A' && name[0] <= 'Z') return name[0];
	if (name.size() == 1 && name[0] >= '0' && name[0] <= '9') return name[0];
	if (name.size() >= 2 && name[0] == 'F') {
		const std::string digits = name.substr(1);
		if (std::all_of(digits.begin(), digits.end(), ::isdigit) &&
			digits.size() <= 2) {
			const int number = std::stoi(digits);
			if (number >= 1 && number <= 12) return KEY_F1 + number - 1;
		}
	}
	for (const Name &entry : names)
		if (name == entry.name) return entry.key;
	return 0;
}

std::string nameOfKey(int key) {
	if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9'))
		return std::string(1, static_cast<char>(key));
	if (key >= KEY_F1 && key <= KEY_F12)
		return "F" + std::to_string(key - KEY_F1 + 1);
	for (const Name &entry : names)
		if (key == entry.key) return entry.name;
	return "?";
}

bool ctrlDown() {
	return IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
}

bool altDown() {
	return IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT);
}

bool shiftDown() {
	return IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
}

bool modifiersMatch(const Keymap::Binding &binding) {
	return binding.ctrl == ctrlDown() && binding.alt == altDown() &&
		   (!binding.shift || shiftDown());
}

} // namespace

Keymap::Keymap() {
	reset();
}

Keymap &Keymap::reset() {
	for (std::size_t i = 0; i < count; ++i) parse(infos[i].spec, _bindings[i]);
	return *this;
}

bool Keymap::parse(const std::string &spec, Binding &binding) {
	Binding		result;
	std::string rest;
	for (char c : spec)
		if (!std::isspace(static_cast<unsigned char>(c)))
			rest += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	while (true) {
		const std::size_t plus = rest.find('+');
		if (plus == std::string::npos || plus + 1 >= rest.size()) break;
		const std::string modifier = rest.substr(0, plus);
		if (modifier == "CTRL")
			result.ctrl = true;
		else if (modifier == "ALT")
			result.alt = true;
		else if (modifier == "SHIFT")
			result.shift = true;
		else
			return false;
		rest = rest.substr(plus + 1);
	}
	result.key = keyFromName(rest);
	if (result.key == 0) return false;
	binding = result;
	return true;
}

std::string Keymap::format(const Binding &binding) {
	std::string text;
	if (binding.ctrl) text += "CTRL+";
	if (binding.alt) text += "ALT+";
	if (binding.shift) text += "SHIFT+";
	return text + nameOfKey(binding.key);
}

bool Keymap::set(Action action, const std::string &spec) {
	return parse(spec, _bindings[static_cast<std::size_t>(action)]);
}

std::string Keymap::spec(Action action) const {
	return format(binding(action));
}

const Keymap::Binding &Keymap::binding(Action action) const noexcept {
	return _bindings[static_cast<std::size_t>(action)];
}

bool Keymap::pressed(Action action) const {
	const Binding &b = binding(action);
	return b.key != 0 && IsKeyPressed(b.key) && modifiersMatch(b);
}

bool Keymap::down(Action action) const {
	const Binding &b = binding(action);
	return b.key != 0 && IsKeyDown(b.key) && modifiersMatch(b);
}

const char *Keymap::key(Action action) noexcept {
	return infos[static_cast<std::size_t>(action)].key;
}

const char *Keymap::label(Action action) noexcept {
	return infos[static_cast<std::size_t>(action)].label;
}
