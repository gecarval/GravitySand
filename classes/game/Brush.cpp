#include "Brush.hpp"

#include <algorithm>
#include <cmath>

Brush::Brush() noexcept
	: _material(0), _stroking(false), _warned(false), _picking(false),
	  _last(raylib::Vector2::Zero()), _pickPress(raylib::Vector2::Zero()) {
}

bool Brush::isErasing() noexcept {
	return IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
}

static bool ctrlDown() {
	return IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
}

Brush &Brush::resizeWithWheel(Settings &settings) {
	const float wheel = GetMouseWheelMove();
	if (wheel == 0.0f || !ctrlDown()) return *this;
	Settings::Entry *radius = settings.findEntry("brush", "radius");
	if (radius != nullptr)
		settings.setNumber(*radius, settings.brush.radius *
										std::pow(_wheelFactor, wheel));
	return *this;
}

Brush &Brush::warnOnce(Notifications &notes, const std::string &text) {
	if (_warned) return *this;
	_warned = true;
	notes.push(Notifications::Level::Warning, text);
	return *this;
}

Brush &Brush::stamp(World &world, const Settings::Brush &brush,
					raylib::Vector2 centre, bool erase, Notifications &notes) {
	const std::int32_t middleX = static_cast<std::int32_t>(std::floor(centre.x));
	const std::int32_t middleY = static_cast<std::int32_t>(std::floor(centre.y));
	const std::int32_t reach =
		static_cast<std::int32_t>(std::floor(brush.radius));
	const float		   limit = brush.radius * brush.radius;
	const bool circle = brush.getShape() == Settings::BrushShape::Circle;
	for (std::int32_t dy = -reach; dy <= reach; ++dy)
		for (std::int32_t dx = -reach; dx <= reach; ++dx) {
			if (circle && static_cast<float>(dx * dx + dy * dy) > limit)
				continue;
			if (erase) {
				world.erase(middleX + dx, middleY + dy);
				continue;
			}
			if (!world.random().chance(brush.density)) continue;
			const World::Spawn result = world.spawn(
				_material, middleX + dx, middleY + dy, brush.replace);
			if (result == World::Spawn::PoolFull)
				warnOnce(notes, TextFormat("Particle limit reached (%zu)",
										   world.getCapacity()));
			else if (result == World::Spawn::ChunkLimit)
				warnOnce(notes, "Chunk limit reached, can't paint here");
		}
	return *this;
}

// A middle click (not a drag, which pans) takes the material under it.
Brush &Brush::pickWithMiddleClick(const World			  &world,
								  const CameraController &camera,
								  bool					  mouseOverUI) {
	if (IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE) && !mouseOverUI) {
		_picking = true;
		_pickPress = GetMousePosition();
	}
	if (!_picking || !IsMouseButtonReleased(MOUSE_BUTTON_MIDDLE)) return *this;
	_picking = false;
	if (_pickPress.Distance(GetMousePosition()) > _pickMaxDrag) return *this;
	const raylib::Vector2 mouse = camera.toWorld(GetMousePosition());
	const Particle		 *particle =
		world.particleAt(static_cast<std::int32_t>(std::floor(mouse.x)),
						 static_cast<std::int32_t>(std::floor(mouse.y)));
	if (particle != nullptr) _material = particle->material;
	return *this;
}

Brush &Brush::update(World &world, const CameraController &camera,
					 Settings &settings, bool mouseOverUI,
					 Notifications &notes) {
	pickWithMiddleClick(world, camera, mouseOverUI);
	if (!mouseOverUI) resizeWithWheel(settings);
	const raylib::Vector2 mouse = camera.toWorld(GetMousePosition());
	if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !mouseOverUI) {
		_stroking = true;
		_warned = false;
		_last = mouse;
	}
	if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) _stroking = false;
	if (!_stroking) return *this;

	const bool	erase = isErasing();
	const float spacing = std::max(0.5f, settings.brush.radius * 0.5f);
	const float distance = _last.Distance(mouse);
	const int	stamps = std::max(1, static_cast<int>(std::ceil(distance / spacing)));
	for (int i = 1; i <= stamps; ++i)
		stamp(world, settings.brush,
			  _last.Lerp(mouse, static_cast<float>(i) / stamps), erase, notes);
	_last = mouse;
	return *this;
}

const Brush &Brush::drawPreview(const CameraController &camera,
								const Settings::Brush  &brush) const {
	const raylib::Vector2 mouse = camera.toWorld(GetMousePosition());
	const raylib::Vector2 centre(std::floor(mouse.x) + 0.5f,
								 std::floor(mouse.y) + 0.5f);
	const float			  line = 1.0f / camera.getZoom();
	const raylib::Color	  color = isErasing()
										  ? raylib::Color(230, 80, 80, 200)
										  : raylib::Color(255, 255, 255, 160);
	const float			  radius = std::floor(brush.radius) + 0.5f;
	if (brush.getShape() == Settings::BrushShape::Circle)
		DrawRing(centre, std::max(0.0f, brush.radius + 0.5f - line),
				 brush.radius + 0.5f, 0.0f, 360.0f, 48, color);
	else
		DrawRectangleLinesEx(raylib::Rectangle(centre.x - radius,
											   centre.y - radius, radius * 2,
											   radius * 2),
							 line, color);
	return *this;
}

Brush &Brush::setMaterial(std::size_t material) noexcept {
	_material = material;
	return *this;
}

std::size_t Brush::getMaterial() const noexcept {
	return _material;
}

std::string_view Brush::className() const noexcept {
	return "Brush";
}
