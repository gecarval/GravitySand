#ifndef CHECKBOX_HPP
#define CHECKBOX_HPP

#include "UI.hpp"

#include <functional>
#include <string>
#include <string_view>

class Checkbox : public UI {
  private:
	std::string				  _label;
	std::function<bool()>	  _getValue;
	std::function<void(bool)> _setValue;
	bool					  _hovered;
	bool					  _pressed;

	static constexpr float _boxSize = 16.0f;
	static constexpr float _labelGap = 8.0f;

	raylib::Rectangle box() const noexcept;

  public:
	Checkbox(const std::string &label, const std::function<bool()> &getValue,
			 const std::function<void(bool)> &setValue,
			 raylib::Vector2				  size = raylib::Vector2(240, 22));
	Checkbox(Checkbox &&other) noexcept = default;
	Checkbox(const Checkbox &other) = default;
	Checkbox &operator=(Checkbox &&other) noexcept = default;
	Checkbox &operator=(const Checkbox &other) = default;
	~Checkbox() noexcept override = default;

	bool update(raylib::Vector2 mouse, Focus &focus) override;
	void draw() const override;

	bool getValue() const;

	std::string_view className() const noexcept override;
};

#endif // CHECKBOX_HPP
