# UI

A small immediate-update widget library for [raylib](https://www.raylib.com/) and C++20: panels, buttons, sliders with typed input, dropdowns, tabs and a right-click menu. It only depends on raylib, raylib-cpp and the `Object` base class, so it can be copied into any raylib project.

## Files

| Copy | What it is |
|---|---|
| `classes/core/Object.*` | base class every widget derives from |
| `classes/ui/*` | the widgets and `Focus` |

You also need raylib 5.x and the raylib-cpp headers (`Vector2.hpp`, `Rectangle.hpp`, `Color.hpp`, ...). Add `core/` and `ui/` to your include path and compile their `.cpp` files with the rest of your code:

```sh
g++ -std=c++20 -Icore -Iui -Iinclude main.cpp core/*.cpp ui/*.cpp \
    lib/libraylib.a -lGL -lm -lpthread -ldl -lrt -lX11
```

### As a static library

In this repo, `make ui` builds `build/libui.a` (core + ui), and the game links against it. Another program can link it the same way:

```sh
make ui
g++ -std=c++20 -O3 -flto -Iclasses/core -Iclasses/ui -Iinclude main.cpp \
    build/libui.a lib/libraylib.a -lGL -lm -lpthread -ldl -lrt -lX11
```

The archive is built with this repo's flags (`-O3 -march=native -flto`), so link it with the same GCC version on a similar CPU. For a portable archive, rebuild without `-march=native` and `-flto`.

## How it works

- **One `Focus` per app.** It remembers which widget owns the mouse (a slider being dragged, a panel being moved) and which one owns the keyboard (a slider value being typed). Other widgets ignore input while it is taken.
- **Every frame, call `update(mouse, focus)`** on your top-level widgets. It returns `true` when the UI used the mouse, so your game can skip its own mouse handling (camera drag, clicks in the world, ...).
- **Then draw:** `draw()` first, `drawOverlay()` after it. Overlays are things that must sit on top of everything, like an open dropdown list.
- **Widgets read and write through callbacks.** A slider gets a getter and a setter instead of owning a value, so it always shows the live value even if something else changes it.
- **`FlexBox` does the layout.** It stacks its children in a column or a row, sizes itself to fit, and can be dragged by its title. A titled box also has a grip in its bottom-right corner: drag it to scale the whole box and its children (0.75× to 3×), or call `setScale`. With an empty title it is just an invisible group, handy for tab pages.

## Widgets

| Widget | Constructor | Notes |
|---|---|---|
| `FlexBox` | `FlexBox(title, position, direction = Column, padding = 10, gap = 8)` | `add<Widget>(args...)` creates a child and returns a reference to it; `setScale(scale)` / `getScale()` |
| `Button` | `Button(label, onClick, size = {240, 28})` | fires on release while still hovered |
| `Slider` | `Slider(label, min, max, step, getValue, setValue, size = {240, 36})` | click the number to type an exact value; Enter applies, Esc cancels |
| `Dropdown` | `Dropdown(label, options, getSelected, onSelect, size = {240, 44})` | options are strings; the index is passed back |
| `TabBar` | `TabBar(labels, onSelect, size = {240, 26})` | `select(index)` switches from code |
| `ContextMenu` | `ContextMenu()` then `addItem(label, action)` | `open(position)`; closes after a choice or a click outside |

All widgets share `setPosition`, `setSize`, `getBounds`, `setVisible` and `isVisible`.

## Example

A window with a draggable panel that changes a circle, and a right-click menu:

```cpp
#include "Button.hpp"
#include "ContextMenu.hpp"
#include "Dropdown.hpp"
#include "FlexBox.hpp"
#include "Focus.hpp"
#include "Slider.hpp"

#include <string>
#include <vector>

int main(void) {
	InitWindow(800, 600, "UI example");
	SetTargetFPS(60);

	float							radius = 60.0f;
	std::size_t						colorIndex = 0;
	const std::vector<std::string> colorNames = {"Red", "Green", "Blue"};
	const Color						colors[] = {RED, GREEN, BLUE};

	Focus	focus;
	FlexBox panel("Circle", raylib::Vector2(10, 10));
	panel.add<Slider>(
		"Radius", 5, 250, 1, [&] { return radius; },
		[&](float value) { radius = value; });
	panel.add<Dropdown>(
		"Colour", colorNames, [&] { return colorIndex; },
		[&](std::size_t index) { colorIndex = index; });
	panel.add<Button>("Reset", [&] {
		radius = 60.0f;
		colorIndex = 0;
	});

	ContextMenu menu;
	menu.addItem("Show / hide panel",
				 [&] { panel.setVisible(!panel.isVisible()); });

	while (!WindowShouldClose()) {
		const raylib::Vector2 mouse = GetMousePosition();
		bool				  mouseOverUI = menu.update(mouse, focus);
		if (!mouseOverUI) mouseOverUI = panel.update(mouse, focus);
		if (!mouseOverUI && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT))
			menu.open(mouse);

		BeginDrawing();
		ClearBackground(BLACK);
		DrawCircle(500, 300, radius, colors[colorIndex]);
		panel.draw();
		panel.drawOverlay();
		menu.draw();
		EndDrawing();
	}
	CloseWindow();
	return 0;
}
```

Update the menu before the panel: when the menu is open it takes clicks first, so a click on a menu item never reaches the panel underneath.

## Making your own widget

Derive from `UI`, then implement `update` and `draw`. Ask `focus` before reacting, and take the mouse while you are being dragged:

```cpp
class Toggle : public UI {
  private:
	bool &_value;

  public:
	explicit Toggle(bool &value) : UI(raylib::Rectangle(0, 0, 28, 28)), _value(value) {}

	bool update(raylib::Vector2 mouse, Focus &focus) override {
		const bool hovered = contains(mouse) && focus.isMouseFreeFor(*this);
		if (hovered && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) _value = !_value;
		return hovered;
	}

	void draw() const override {
		DrawRectangleRec(_bounds, _value ? _activeColor : _idleColor);
	}
};
```

The colours and font size live in `UI.hpp` (`_panelColor`, `_activeColor`, `_textColor`, `_fontSize`, ...), so one edit there restyles every widget.
