#ifndef CONTEXTMENU_HPP
#define CONTEXTMENU_HPP

#include "Button.hpp"
#include "UI.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

class ContextMenu : public UI {
  private:
	std::vector<Button> _items;

	static constexpr float _itemWidth = 200.0f;
	static constexpr float _itemHeight = 26.0f;
	static constexpr float _padding = 4.0f;

	ContextMenu &layout();

  public:
	ContextMenu();
	ContextMenu(ContextMenu &&other) noexcept = default;
	ContextMenu(const ContextMenu &other) = default;
	ContextMenu &operator=(ContextMenu &&other) noexcept = default;
	ContextMenu &operator=(const ContextMenu &other) = default;
	~ContextMenu() noexcept override = default;

	ContextMenu &addItem(const std::string			 &label,
						 const std::function<void()> &action);
	ContextMenu &open(raylib::Vector2 position);
	ContextMenu &close() noexcept;

	bool		 update(raylib::Vector2 mouse, Focus &focus) override;
	void		 draw() const override;
	ContextMenu &setPosition(raylib::Vector2 position) override;

	std::string_view className() const noexcept override;
};

#endif // CONTEXTMENU_HPP
