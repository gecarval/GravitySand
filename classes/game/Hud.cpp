#include "Hud.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

static const raylib::Color panelColor(28, 28, 34, 220);
static const raylib::Color textColor(230, 230, 235, 255);
static const raylib::Color dimColor(150, 150, 165, 255);
static const raylib::Color warnColor(230, 170, 60, 255);

std::int64_t Hud::floorDiv(std::int64_t value, std::int64_t divisor) {
	const std::int64_t quotient = value / divisor;
	return (value % divisor != 0 && (value < 0) != (divisor < 0))
			   ? quotient - 1
			   : quotient;
}

const Hud &Hud::draw(const Frame &frame) const {
	if (frame.settings.debug.overlay) drawOverlay(frame);
	if (frame.settings.debug.statusBar) drawStatusBar(frame);
	return *this;
}

std::string Hud::stateText(const Frame &frame) const {
	if (frame.clock.isPaused()) return "Paused";
	std::string text = TextFormat("Running x%.1f", frame.settings.time.speed);
	if (frame.clock.isBehind()) text += " (behind)";
	return text;
}

const Hud &Hud::drawOverlay(const Frame &frame) const {
	const Settings::World &config = frame.world.getConfig();
	const std::string	   world =
		frame.world.isFixed()
				 ? TextFormat("World: Fixed %dx%d", static_cast<int>(config.width),
							  static_cast<int>(config.height))
				 : TextFormat("World: Infinite, chunks of %d",
							  config.getChunkCells());
	const std::vector<std::string> lines = {
		TextFormat("FPS %d (%.1f ms)", GetFPS(), GetFrameTime() * 1000.0f),
		TextFormat("Sim %.2f ms, %d ticks this frame", frame.clock.getSimMs(),
				   frame.clock.getLastSteps()),
		TextFormat("Tick %llu at %d/s, %s",
				   static_cast<unsigned long long>(frame.clock.getTick()),
				   static_cast<int>(frame.settings.time.tickRate),
				   stateText(frame).c_str()),
		TextFormat("Particles %zu / %zu", frame.world.getParticleCount(),
				   frame.world.getCapacity()),
		TextFormat("Chunks %zu (%zu awake)%s", frame.world.getChunkCount(),
				   frame.world.getAwakeChunkCount(),
				   frame.world.isChunkLimitHit() ? ", limit reached" : ""),
		world,
		TextFormat("Seed %d", static_cast<int>(config.seed)),
		std::string("Compute: CPU (GPU compute ") +
			(frame.gpuCompute ? "available)" : "unavailable)"),
		"Space pause  . step  Tab settings  Esc menu  F3 hide",
	};
	int width = 0;
	for (const std::string &line : lines)
		width = std::max(width, MeasureText(line.c_str(), _fontSize));
	const float lineHeight = _fontSize + _lineGap;
	const raylib::Rectangle box(GetScreenWidth() - width - 3 * _margin, _margin,
								width + 2 * _margin,
								lines.size() * lineHeight + _margin);
	DrawRectangleRec(box, panelColor);
	float y = box.y + _margin / 2 + _lineGap / 2;
	for (const std::string &line : lines) {
		const bool warn = line.find("behind") != std::string::npos ||
						  line.find("limit reached") != std::string::npos;
		DrawText(line.c_str(), static_cast<int>(box.x + _margin),
				 static_cast<int>(y), _fontSize, warn ? warnColor : textColor);
		y += lineHeight;
	}
	return *this;
}

std::string Hud::pointerText(const Frame &frame) const {
	const raylib::Vector2 mouse = frame.camera.toWorld(GetMousePosition());
	const std::int64_t	  cellX = static_cast<std::int64_t>(std::floor(mouse.x));
	const std::int64_t	  cellY = static_cast<std::int64_t>(std::floor(mouse.y));
	std::string text = TextFormat("World (%.2f, %.2f)", mouse.x, mouse.y);
	if (!frame.world.contains(mouse)) return text + "   outside the world";
	text += TextFormat("   Cell (%lld, %lld)", static_cast<long long>(cellX),
					   static_cast<long long>(cellY));
	if (!frame.world.isFixed()) {
		const int size = frame.world.getConfig().getChunkCells();
		text += TextFormat("   Chunk (%lld, %lld)",
						   static_cast<long long>(floorDiv(cellX, size)),
						   static_cast<long long>(floorDiv(cellY, size)));
	}
	return text + "   " + particleText(frame, cellX, cellY);
}

std::string Hud::particleText(const Frame &frame, std::int64_t cellX,
							  std::int64_t cellY) const {
	const Particle *particle = frame.world.particleAt(
		static_cast<std::int32_t>(cellX), static_cast<std::int32_t>(cellY));
	if (particle == nullptr) return "empty";
	const Substance &material = frame.world.getMaterials().at(particle->material);
	std::string text = TextFormat(
		"%s  %.0f C  v(%.1f, %.1f)", material.getName().c_str(),
		particle->temperature, particle->velocityX, particle->velocityY);
	if (material.hasLifetime()) text += TextFormat("  life %.2fs", particle->life);
	return text;
}

const Hud &Hud::drawStatusBar(const Frame &frame) const {
	const float				screenWidth = static_cast<float>(GetScreenWidth());
	const float				top = GetScreenHeight() - barHeight;
	const raylib::Rectangle bar(0, top, screenWidth, barHeight);
	const int textY = static_cast<int>(top + (barHeight - _fontSize) / 2);
	DrawRectangleRec(bar, panelColor);
	DrawText(pointerText(frame).c_str(), static_cast<int>(_margin), textY,
			 _fontSize, textColor);

	const MaterialRegistry &materials = frame.world.getMaterials();
	const std::string brush =
		frame.brushMaterial < materials.size()
			? materials.at(frame.brushMaterial).getName()
			: std::string("-");
	const std::string right = TextFormat(
		"Brush %s   Zoom %.2fx   %s   %s",
		brush.c_str(), frame.camera.getZoom(),
		frame.world.isFixed() ? "Fixed" : "Infinite", stateText(frame).c_str());
	const int width = MeasureText(right.c_str(), _fontSize);
	DrawText(right.c_str(), static_cast<int>(screenWidth - width - _margin),
			 textY, _fontSize,
			 frame.clock.isPaused() ? warnColor : dimColor);
	return *this;
}

std::string_view Hud::className() const noexcept {
	return "Hud";
}
