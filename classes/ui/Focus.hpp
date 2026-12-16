#ifndef FOCUS_HPP
#define FOCUS_HPP

#include "Object.hpp"

#include <string_view>

class UI;

class Focus : public Object {
  private:
	const UI *_mouseOwner;
	const UI *_keyboardOwner;

  public:
	Focus() noexcept;
	Focus(Focus &&other) noexcept = default;
	Focus(const Focus &other) = delete;
	Focus &operator=(Focus &&other) noexcept = default;
	Focus &operator=(const Focus &other) = delete;
	~Focus() noexcept override = default;

	bool   captureMouse(const UI &widget) noexcept;
	Focus &releaseMouse(const UI &widget) noexcept;
	bool   hasMouse(const UI &widget) const noexcept;
	bool   isMouseFreeFor(const UI &widget) const noexcept;
	bool   isMouseCaptured() const noexcept;

	bool   captureKeyboard(const UI &widget) noexcept;
	Focus &releaseKeyboard(const UI &widget) noexcept;
	bool   hasKeyboard(const UI &widget) const noexcept;
	bool   isKeyboardCaptured() const noexcept;

	Focus &releaseAll() noexcept;

	std::string_view className() const noexcept override;
};

#endif // FOCUS_HPP
