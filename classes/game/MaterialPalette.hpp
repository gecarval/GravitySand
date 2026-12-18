#ifndef MATERIALPALETTE_HPP
#define MATERIALPALETTE_HPP

#include "MaterialRegistry.hpp"
#include "UI.hpp"

#include <cstddef>
#include <functional>
#include <string_view>

// A row of material swatches with their hotkeys; the hovered or selected
// material's name is shown under the row.
class MaterialPalette : public UI {
  public:
	using Getter = std::function<std::size_t()>;
	using Setter = std::function<void(std::size_t)>;

  private:
	const MaterialRegistry &_materials;
	Getter					_getSelected;
	Setter					_onSelect;
	std::size_t				_hovered;

	static constexpr std::size_t _none = static_cast<std::size_t>(-1);
	static constexpr float		 _swatch = 30.0f;
	static constexpr float		 _gap = 6.0f;
	static constexpr float		 _padding = 8.0f;
	static constexpr float		 _captionHeight = 20.0f;
	static constexpr float		 _minWidth = 440.0f;

	raylib::Rectangle swatchBounds(std::size_t index) const noexcept;
	std::size_t		  swatchAt(raylib::Vector2 point) const noexcept;

  public:
	MaterialPalette(const MaterialRegistry &materials, const Getter &getSelected,
					const Setter &onSelect);
	MaterialPalette(MaterialPalette &&other) noexcept = default;
	MaterialPalette(const MaterialPalette &other) = default;
	MaterialPalette &operator=(MaterialPalette &&other) noexcept = delete;
	MaterialPalette &operator=(const MaterialPalette &other) = delete;
	~MaterialPalette() noexcept override = default;

	bool update(raylib::Vector2 mouse, Focus &focus) override;
	void draw() const override;

	static const char *hotkeyLabel(std::size_t index) noexcept;

	std::string_view className() const noexcept override;
};

#endif // MATERIALPALETTE_HPP
