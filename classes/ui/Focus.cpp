#include "Focus.hpp"

Focus::Focus() noexcept : _mouseOwner(nullptr), _keyboardOwner(nullptr) {
}

bool Focus::captureMouse(const UI &widget) noexcept {
	if (!isMouseFreeFor(widget)) return false;
	_mouseOwner = &widget;
	return true;
}

Focus &Focus::releaseMouse(const UI &widget) noexcept {
	if (hasMouse(widget)) _mouseOwner = nullptr;
	return *this;
}

bool Focus::hasMouse(const UI &widget) const noexcept {
	return _mouseOwner == &widget;
}

bool Focus::isMouseFreeFor(const UI &widget) const noexcept {
	return _mouseOwner == nullptr || _mouseOwner == &widget;
}

bool Focus::isMouseCaptured() const noexcept {
	return _mouseOwner != nullptr;
}

bool Focus::captureKeyboard(const UI &widget) noexcept {
	if (_keyboardOwner != nullptr && _keyboardOwner != &widget) return false;
	_keyboardOwner = &widget;
	return true;
}

Focus &Focus::releaseKeyboard(const UI &widget) noexcept {
	if (hasKeyboard(widget)) _keyboardOwner = nullptr;
	return *this;
}

bool Focus::hasKeyboard(const UI &widget) const noexcept {
	return _keyboardOwner == &widget;
}

bool Focus::isKeyboardCaptured() const noexcept {
	return _keyboardOwner != nullptr;
}

Focus &Focus::releaseAll() noexcept {
	_mouseOwner = nullptr;
	_keyboardOwner = nullptr;
	return *this;
}

std::string_view Focus::className() const noexcept {
	return "Focus";
}
