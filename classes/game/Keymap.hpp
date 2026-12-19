#ifndef KEYMAP_HPP
#define KEYMAP_HPP

#include <array>
#include <cstddef>
#include <string>
#include <vector>

// Keyboard shortcuts by action, remappable in settings.json under "keys":
// { "pause": "SPACE", "undo": "CTRL+Z", ... }. A binding is one key plus
// optional CTRL / ALT / SHIFT; Ctrl and Alt must match exactly, Shift only
// when the binding names it (Shift also means "erase" while painting).
// The arrow keys and +/- always pan and zoom as well.
class Keymap {
  public:
	enum class Action : std::size_t {
		Pause,
		Step,
		Settings,
		Overlay,
		Help,
		Menu,
		Heat,
		Cool,
		Inspect,
		Follow,
		Undo,
		QuickSave,
		QuickLoad,
		PanUp,
		PanDown,
		PanLeft,
		PanRight,
		ZoomIn,
		ZoomOut,
		Count
	};

	struct Binding {
		int	 key = 0;
		bool ctrl = false;
		bool alt = false;
		bool shift = false;
	};

	static constexpr std::size_t count = static_cast<std::size_t>(Action::Count);

  private:
	std::array<Binding, count> _bindings;

  public:
	Keymap();

	bool pressed(Action action) const;
	bool down(Action action) const;

	Keymap		&reset();
	bool		 set(Action action, const std::string &spec);
	std::string	 spec(Action action) const;
	const Binding &binding(Action action) const noexcept;

	static const char *key(Action action) noexcept;
	static const char *label(Action action) noexcept;
	static bool		   parse(const std::string &spec, Binding &binding);
	static std::string format(const Binding &binding);
};

#endif // KEYMAP_HPP
