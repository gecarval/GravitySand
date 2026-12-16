#ifndef FLEXBOX_HPP
#define FLEXBOX_HPP

#include "UI.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class FlexBox : public UI {
  public:
	enum class Direction { Column, Row };

  private:
	std::string						 _title;
	Direction						 _direction;
	float							 _padding;
	float							 _gap;
	std::vector<std::unique_ptr<UI>> _children;
	raylib::Vector2					 _dragOffset;
	float							 _scale;
	bool							 _resizing;
	bool							 _gripHovered;

	static constexpr float _titleHeight = 24.0f;
	static constexpr float _gripSize = 12.0f;
	static constexpr float _minScale = 0.75f;
	static constexpr float _maxScale = 3.0f;
	static constexpr float _screenMargin = 8.0f;

	bool			  hasTitle() const noexcept;
	float			  titleHeight() const noexcept;
	raylib::Rectangle titleBar() const noexcept;
	raylib::Rectangle resizeGrip() const noexcept;
	raylib::Vector2	  toLocal(raylib::Vector2 screen) const noexcept;
	raylib::Rectangle childViewport() const noexcept;
	void			  updateGripHover(raylib::Vector2 local, Focus &focus);
	float			  fittingScale() const noexcept;
	void			  keepOnScreen();
	void			  beginScale() const;
	void			  endScale() const;
	void			  drawFrame() const;
	void			  drawGrip() const;
	bool			  startedDragging(raylib::Vector2 mouse, Focus &focus);
	bool			  dragTo(raylib::Vector2 mouse, Focus &focus);

  public:
	FlexBox(const std::string &title, raylib::Vector2 position,
			Direction direction = Direction::Column, float padding = 10.0f,
			float gap = 8.0f);
	FlexBox(FlexBox &&other) noexcept = default;
	FlexBox(const FlexBox &other) = delete;
	FlexBox &operator=(FlexBox &&other) noexcept = default;
	FlexBox &operator=(const FlexBox &other) = delete;
	~FlexBox() noexcept override = default;

	template <typename T, typename... Args> T &add(Args &&...args);
	FlexBox									  &add(std::unique_ptr<UI> child);
	FlexBox									  &layout();

	bool	 update(raylib::Vector2 mouse, Focus &focus) override;
	void	 draw() const override;
	void	 drawOverlay() const override;
	FlexBox &setPosition(raylib::Vector2 position) override;
	FlexBox &setScale(float scale) noexcept;
	float	 getScale() const noexcept;

	std::string_view className() const noexcept override;
};

template <typename T, typename... Args> T &FlexBox::add(Args &&...args) {
	std::unique_ptr<T> child = std::make_unique<T>(std::forward<Args>(args)...);
	T				  &added = *child;
	add(std::move(child));
	return added;
}

#endif // FLEXBOX_HPP
