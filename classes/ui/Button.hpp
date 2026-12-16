#ifndef BUTTON_HPP
#define BUTTON_HPP

#include "UI.hpp"

#include <functional>
#include <string>
#include <string_view>

class Button : public UI {
  private:
	std::string			  _label;
	std::function<void()> _onClick;
	bool				  _hovered;
	bool				  _pressed;

  public:
	Button(const std::string &label, const std::function<void()> &onClick,
		   raylib::Vector2 size = raylib::Vector2(240, 28));
	Button(Button &&other) noexcept = default;
	Button(const Button &other) = default;
	Button &operator=(Button &&other) noexcept = default;
	Button &operator=(const Button &other) = default;
	~Button() noexcept override = default;

	bool update(raylib::Vector2 mouse, Focus &focus) override;
	void draw() const override;

	const std::string &getLabel() const noexcept;
	Button			  &setLabel(const std::string &label);
	Button			  &setOnClick(const std::function<void()> &onClick);

	std::string_view className() const noexcept override;
};

#endif // BUTTON_HPP
