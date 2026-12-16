#ifndef TABBAR_HPP
#define TABBAR_HPP

#include "UI.hpp"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

class TabBar : public UI {
  private:
	std::vector<std::string>		 _labels;
	std::function<void(std::size_t)> _onSelect;
	std::size_t						 _selected;
	std::size_t						 _hovered;

	static constexpr std::size_t _none = static_cast<std::size_t>(-1);

	float			  labelWidth(std::size_t index) const noexcept;
	float			  tabWidth(std::size_t index) const noexcept;
	raylib::Rectangle tabBounds(std::size_t index) const noexcept;
	std::size_t		  tabAt(raylib::Vector2 point) const noexcept;

  public:
	TabBar(const std::vector<std::string>		  &labels,
		   const std::function<void(std::size_t)> &onSelect,
		   raylib::Vector2 size = raylib::Vector2(240, 26));
	TabBar(TabBar &&other) noexcept = default;
	TabBar(const TabBar &other) = default;
	TabBar &operator=(TabBar &&other) noexcept = default;
	TabBar &operator=(const TabBar &other) = default;
	~TabBar() noexcept override = default;

	bool update(raylib::Vector2 mouse, Focus &focus) override;
	void draw() const override;

	std::size_t getSelected() const noexcept;
	TabBar	   &select(std::size_t index);

	std::string_view className() const noexcept override;
};

#endif // TABBAR_HPP
