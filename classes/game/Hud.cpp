#include "Hud.hpp"

#include "Heatmap.hpp"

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
	drawLegend(frame);
	if (frame.settings.debug.statusBar) drawStatusBar(frame);
	return *this;
}

std::string Hud::stateText(const Frame &frame) const {
	if (frame.clock.isPaused()) return "Paused";
	std::string text = TextFormat("Running x%.1f", frame.settings.time.speed);
	if (frame.clock.isBehind()) text += " (behind)";
	return text;
}

// Which path evaluated the gravity field, and why it isn't the GPU.
std::string Hud::computeText(const Frame &frame) const {
	if (!frame.world.isFieldMode())
		return std::string("Compute: CPU (GPU compute ") +
			   (frame.gpuCompute ? "available)" : "unavailable)");
	const World::ComputeStatus &status = frame.world.getComputeStatus();
	std::string text = TextFormat("Compute: %s, %zu samples in %.2f ms",
								  status.reason.c_str(), status.samples,
								  status.ms);
	if (!frame.gpuCompute)
		text += " (no GPU compute)";
	else if (!frame.gpuError.empty())
		text += " (" + frame.gpuError + ")";
	if (frame.settings.debug.compareCompute)
		text += TextFormat(", CPU/GPU diff %.4f%%", status.compareError * 100.0f);
	return text;
}

std::string Hud::gravityText(const Frame &frame) const {
	const Settings::Gravity &gravity = frame.settings.gravity;
	std::string				 text = "Gravity:";
	if (gravity.uniform && gravity.uniformStrength > 0.0f)
		text += TextFormat(" uniform %.0f", gravity.uniformStrength);
	if (gravity.nbody)
		text += TextFormat(" n-body (%zu nodes, %zu samples)",
						   frame.world.getGravityField().getNodes().size(),
						   frame.world.getFieldEvaluations());
	if (!frame.world.getAttractors().empty())
		text += TextFormat(" %zu attractors", frame.world.getAttractors().size());
	if (frame.world.isFieldMode())
		text += TextFormat(", %.2f ms", frame.world.getGravityMs());
	if (text == "Gravity:") text += " none";
	return text;
}

// Reactions in the last second, with the busiest two.
std::string Hud::reactionText(const Frame &frame) const {
	const ReactionTable			   *table = frame.world.getReactions();
	const std::vector<std::size_t> &rates = frame.world.getReactionRates();
	if (table == nullptr || !frame.settings.thermal.reactions)
		return "Reactions off";
	std::vector<std::size_t> order;
	std::size_t				 total = 0;
	for (std::size_t i = 0; i < rates.size() && i < table->size(); ++i) {
		total += rates[i];
		if (rates[i] > 0) order.push_back(i);
	}
	std::sort(order.begin(), order.end(), [&rates](std::size_t a, std::size_t b) {
		return rates[a] > rates[b];
	});
	std::string text = TextFormat("Reactions %zu/s", total);
	for (std::size_t i = 0; i < order.size() && i < 2; ++i)
		text += TextFormat("%s %s %zu", i == 0 ? ":" : ",",
						   table->at(order[i]).label.c_str(), rates[order[i]]);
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
		TextFormat("Stepped %zu last tick (the rest sleep)",
				   frame.world.getSteppedCount()),
		TextFormat("Chunks %zu (%zu awake)%s", frame.world.getChunkCount(),
				   frame.world.getAwakeChunkCount(),
				   frame.world.isChunkLimitHit() ? ", limit reached" : ""),
		gravityText(frame),
		reactionText(frame),
		TextFormat("Water total %zu (water, vapour, cloud, ice, snow)",
				   frame.world.countWater()),
		frame.world.getClampedCount() > 0
			? TextFormat("Temperatures clamped: %zu last tick",
						 frame.world.getClampedCount())
			: std::string("Temperatures OK"),
		world,
		TextFormat("Seed %d", static_cast<int>(config.seed)),
		computeText(frame),
		TextFormat("Tick %.2f ms: gravity %.2f scan %.2f heat %.2f "
				   "reactions %.2f settle %.2f",
				   frame.world.getTimings().total,
				   frame.world.getTimings().gravity,
				   frame.world.getTimings().scan, frame.world.getTimings().heat,
				   frame.world.getTimings().reactions,
				   frame.world.getTimings().settle),
		"Space pause  . step  Tab settings  Esc menu  F3 hide  H heat  C cool",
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
						  line.find("limit reached") != std::string::npos ||
						  line.find("clamped") != std::string::npos;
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
	const World::LocalGravity gravity = frame.world.gravityAtPoint(mouse.x, mouse.y);
	if (gravity.strength > 0.0f)
		text += TextFormat("   g %.1f%s  h %.0f", gravity.strength,
						   gravity.hasDown ? "" : " (floats)", gravity.height);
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
	std::string brush = frame.brushMaterial < materials.size()
							? materials.at(frame.brushMaterial).getName()
							: std::string("-");
	switch (frame.settings.brush.getTool()) {
	case Settings::BrushTool::Heat:
		brush = TextFormat("Heat +%.0f C/s", frame.settings.brush.heatRate);
		break;
	case Settings::BrushTool::Cool:
		brush = TextFormat("Cool -%.0f C/s", frame.settings.brush.heatRate);
		break;
	case Settings::BrushTool::Paint:
		break;
	}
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

// Colour bar for the debug render modes, bottom left.
const Hud &Hud::drawLegend(const Frame &frame) const {
	const auto mode =
		static_cast<Settings::RenderMode>(frame.settings.render.mode);
	if (mode == Settings::RenderMode::Material) return *this;
	const char *title = "";
	std::string low;
	std::string high;
	switch (mode) {
	case Settings::RenderMode::Temperature:
		title = "Temperature";
		low = TextFormat("%.0f C", Heatmap::minTemperature);
		high = TextFormat("%.0f C", Heatmap::maxTemperature);
		break;
	case Settings::RenderMode::Velocity:
		title = "Speed";
		low = "0";
		high = TextFormat("%.0f cells/s", Heatmap::maxSpeed);
		break;
	case Settings::RenderMode::Density:
		title = "Density (log)";
		low = TextFormat("1e%.0f", Heatmap::minDensityLog);
		high = TextFormat("1e%.0f", Heatmap::maxDensityLog);
		break;
	case Settings::RenderMode::Sleeping:
		title = "Green: awake   Dark: asleep";
		break;
	case Settings::RenderMode::Material:
		break;
	}
	constexpr float width = 220.0f;
	constexpr float barHeightPx = 10.0f;
	const float		bar = frame.settings.debug.statusBar ? barHeight : 0.0f;
	const float		bottom = GetScreenHeight() - bar - _margin;
	const raylib::Rectangle box(_margin, bottom - 52.0f, width + 2 * _margin,
								52.0f);
	DrawRectangleRec(box, panelColor);
	DrawText(title, static_cast<int>(box.x + _margin),
			 static_cast<int>(box.y + 6), _fontSize, textColor);
	if (mode == Settings::RenderMode::Sleeping) return *this;
	const float barY = box.y + 26.0f;
	for (int i = 0; i < static_cast<int>(width); ++i)
		DrawRectangle(static_cast<int>(box.x + _margin) + i,
					  static_cast<int>(barY), 1, static_cast<int>(barHeightPx),
					  Heatmap::sample(static_cast<float>(i) / width));
	DrawText(low.c_str(), static_cast<int>(box.x + _margin),
			 static_cast<int>(barY + barHeightPx + 2), 10, dimColor);
	const int highWidth = MeasureText(high.c_str(), 10);
	DrawText(high.c_str(),
			 static_cast<int>(box.x + _margin + width) - highWidth,
			 static_cast<int>(barY + barHeightPx + 2), 10, dimColor);
	return *this;
}

std::string_view Hud::className() const noexcept {
	return "Hud";
}
