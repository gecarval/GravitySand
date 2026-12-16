#ifndef DROPDOWN_HPP
#define DROPDOWN_HPP

#include "UI.hpp"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

class Dropdown : public UI {
  public:
	using Getter = std::function<std::size_t()>;
	using Setter = std::function<void(std::size_t)>;

  private:
	std::string				 _label;
	std::vector<std::string> _options;
	Getter					 _getSelected;
	Setter					 _onSelect;
	bool					 _open;
	bool					 _hovered;
	std::size_t				 _hoveredOption;
	std::size_t				 _firstVisible;

	static constexpr std::size_t _none = static_cast<std::size_t>(-1);
	static constexpr float		 _labelHeight = 18.0f;
	static constexpr float		 _optionHeight = 24.0f;
	static constexpr float		 _scrollBarWidth = 4.0f;

	raylib::Rectangle box() const noexcept;
	raylib::Rectangle listBounds() const noexcept;
	raylib::Rectangle optionBounds(std::size_t index) const noexcept;
	std::size_t		  optionAt(raylib::Vector2 point) const noexcept;
	std::size_t		  visibleCount() const noexcept;
	Dropdown		 &scrollTo(std::size_t first) noexcept;
	Dropdown		 &scrollWithWheel(raylib::Vector2 mouse) noexcept;
	const Dropdown	 &drawScrollBar() const;
	std::size_t		  getSelected() const;
	Dropdown		 &handleRelease(Focus &focus);
	const Dropdown	 &drawText(const std::string	   &text,
							   const raylib::Rectangle &area) const;

  public:
	Dropdown(const std::string &label, const std::vector<std::string> &options,
			 const Getter &getSelected, const Setter &onSelect,
			 raylib::Vector2 size = raylib::Vector2(240, 44));
	Dropdown(Dropdown &&other) noexcept = default;
	Dropdown(const Dropdown &other) = default;
	Dropdown &operator=(Dropdown &&other) noexcept = default;
	Dropdown &operator=(const Dropdown &other) = default;
	~Dropdown() noexcept override = default;

	bool update(raylib::Vector2 mouse, Focus &focus) override;
	void draw() const override;
	void drawOverlay() const override;

	std::string_view className() const noexcept override;
};

#endif // DROPDOWN_HPP
