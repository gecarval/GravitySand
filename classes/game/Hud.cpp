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
	drawInspector(frame);
	if (frame.showHelp) drawHelp(frame);
	return *this;
}

// Every mapped shortcut with its current key, plus the fixed mouse and
// number-key controls.
const Hud &Hud::drawHelp(const Frame &frame) const {
	std::vector<std::pair<std::string, std::string>> rows;
	for (std::size_t i = 0; i < Keymap::count; ++i) {
		const auto action = static_cast<Keymap::Action>(i);
		rows.emplace_back(frame.settings.keys.spec(action),
						  Keymap::label(action));
	}
	rows.emplace_back("1-9, 0", "Pick a material (Paint tool)");
	rows.emplace_back("Left mouse", "Paint / heat / cool / inspect");
	rows.emplace_back("Shift + left", "Erase");
	rows.emplace_back("Ctrl + wheel", "Brush radius");
	rows.emplace_back("Wheel", "Zoom");
	rows.emplace_back("Middle click", "Pick the material under the mouse");
	rows.emplace_back("Right / middle drag", "Pan");
	rows.emplace_back("Right click", "Attractor menu");
	rows.emplace_back("Drop a .gsnd file", "Load that world");
	const float lineHeight = _fontSize + _lineGap;
	int			keyWidth = 0;
	int			width = MeasureText("Shortcuts (remap them in "
									"config/settings.json, \"keys\")",
									_fontSize);
	for (const auto &[key, label] : rows)
		keyWidth = std::max(keyWidth, MeasureText(key.c_str(), _fontSize));
	for (const auto &[key, label] : rows)
		width = std::max(width, keyWidth + 20 +
									MeasureText(label.c_str(), _fontSize));
	const float height = (rows.size() + 2) * lineHeight + 2 * _margin;
	const raylib::Rectangle box((GetScreenWidth() - width) / 2.0f - _margin,
								std::max(_margin, (GetScreenHeight() - height) / 2),
								width + 2 * _margin, height);
	DrawRectangleRec(box, raylib::Color(20, 20, 26, 235));
	DrawRectangleLinesEx(box, 1.0f, raylib::Color(90, 90, 110, 255));
	float y = box.y + _margin;
	DrawText("Shortcuts (remap them in config/settings.json, \"keys\")",
			 static_cast<int>(box.x + _margin), static_cast<int>(y), _fontSize,
			 textColor);
	y += 2 * lineHeight;
	for (const auto &[key, label] : rows) {
		DrawText(key.c_str(), static_cast<int>(box.x + _margin),
				 static_cast<int>(y), _fontSize, warnColor);
		DrawText(label.c_str(), static_cast<int>(box.x + _margin + keyWidth + 20),
				 static_cast<int>(y), _fontSize, textColor);
		y += lineHeight;
	}
	return *this;
}

static void drawGraph(const std::vector<float> &values, raylib::Rectangle area,
					  raylib::Color color, const char *title) {
	DrawRectangleLinesEx(area, 1.0f, raylib::Color(70, 70, 85, 255));
	if (values.empty()) return;
	const auto [low, high] = std::minmax_element(values.begin(), values.end());
	const float span = std::max(*high - *low, 1e-3f);
	DrawText(TextFormat("%s %.1f (%.1f..%.1f)", title, values.back(), *low,
						*high),
			 static_cast<int>(area.x + 4), static_cast<int>(area.y + 2), 10,
			 dimColor);
	for (std::size_t i = 1; i < values.size(); ++i) {
		const auto point = [&](std::size_t k) {
			return raylib::Vector2(
				area.x + area.width * static_cast<float>(k) / 599.0f,
				area.y + area.height - 2 -
					(area.height - 16) * (values[k] - *low) / span);
		};
		DrawLineV(point(i - 1), point(i), color);
	}
}

// The inspected particle: what it is, where, and the last 10 s (600 ticks)
// of its temperature and speed.
const Hud &Hud::drawInspector(const Frame &frame) const {
	const Particle *particle = frame.world.getTracked();
	if (particle == nullptr) return *this;
	const Substance &material = frame.world.getMaterials().at(particle->material);
	const World::LocalGravity gravity = frame.world.gravityAtPoint(
		particle->x + particle->offsetX, particle->y + particle->offsetY);
	std::vector<std::string> lines = {
		TextFormat("Inspecting: %s%s", material.getName().c_str(),
				   frame.following ? " (camera follows)" : ""),
		TextFormat("Cell (%d, %d)  offset (%.2f, %.2f)", particle->x,
				   particle->y, particle->offsetX, particle->offsetY),
		TextFormat("Velocity (%.1f, %.1f) cells/s",
				   particle->velocityX, particle->velocityY),
		TextFormat("%.1f C   %s", particle->temperature,
				   frame.world.isAsleep(*particle) ? "asleep" : "awake"),
		TextFormat("Gravity %.1f, height %.0f", gravity.strength,
				   gravity.height),
	};
	if (material.hasLifetime())
		lines.push_back(TextFormat("Life %.2f s", particle->life));
	if (const World::Body *body = frame.world.bodyOf(*particle))
		lines.push_back(TextFormat("Body #%u: %zu cells, moving (%.1f, %.1f)",
								   static_cast<unsigned>(particle->body),
								   body->cells, body->velocityX,
								   body->velocityY));
	else if (frame.settings.gravity.nbody && frame.settings.gravity.bodyMotion)
		lines.push_back("Loose (not part of a body)");
	constexpr float width = 300.0f;
	constexpr float graphHeight = 70.0f;
	const float		lineHeight = _fontSize + _lineGap;
	const float		height = lines.size() * lineHeight + 2 * graphHeight +
						 4 * _margin;
	const raylib::Rectangle box(GetScreenWidth() - width - 3 * _margin,
								GetScreenHeight() - height - barHeight - 80.0f,
								width + 2 * _margin, height);
	DrawRectangleRec(box, panelColor);
	float y = box.y + _margin;
	for (const std::string &line : lines) {
		DrawText(line.c_str(), static_cast<int>(box.x + _margin),
				 static_cast<int>(y), _fontSize, textColor);
		y += lineHeight;
	}
	y += _margin / 2;
	drawGraph(frame.world.getTrackedTemperature(),
			  raylib::Rectangle(box.x + _margin, y, width, graphHeight),
			  raylib::Color(255, 140, 60, 255), "C");
	y += graphHeight + _margin;
	drawGraph(frame.world.getTrackedSpeed(),
			  raylib::Rectangle(box.x + _margin, y, width, graphHeight),
			  raylib::Color(90, 200, 255, 255), "cells/s");
	return *this;
}

std::string Hud::stateText(const Frame &frame) const {
	if (frame.clock.isPaused()) return "Paused";
	std::string text = TextFormat("Running x%.1f", frame.settings.time.speed);
	if (frame.clock.isBehind()) text += " (behind)";
	return text;
}

// One line per simulation: which path ran it, and why it isn't the GPU.
std::vector<std::string> Hud::computeLines(const Frame &frame) const {
	const World::ComputeStatus	&status = frame.world.getComputeStatus();
	const Settings::ComputeModes &modes = frame.settings.compute;
	const World::Timings		&timings = frame.world.getTimings();
	std::vector<std::string>	 lines;
	std::string					 gpu = frame.gpuCompute
											   ? "Compute: GPU available"
											   : "Compute: no GPU compute";
	if (frame.gpuCompute && !frame.gpuError.empty())
		gpu += " (" + frame.gpuError + ")";
	lines.push_back(gpu);
	if (frame.world.isFieldMode()) {
		std::string field = TextFormat("Gravity field: %s, %zu samples in %.2f ms",
									   status.reason.c_str(), status.samples,
									   status.ms);
		if (modes.compareGravity)
			field += TextFormat(", CPU/GPU diff %.4f%%",
								status.compareError * 100.0f);
		lines.push_back(field);
		if (frame.settings.gravity.nbody)
			lines.push_back("Gravity tree: " + status.treeReason);
	} else {
		lines.push_back("Gravity field: none (uniform gravity only)");
	}
	std::string heat = TextFormat("Heat: %s, %zu particles in %.2f ms",
								  status.heatReason.c_str(),
								  status.heatParticles, status.heatMs);
	if (modes.compareHeat)
		heat += TextFormat(", CPU/GPU max diff %.3f C", status.heatCompare);
	lines.push_back(heat);
	if (frame.settings.fluids.getModel() == Settings::FluidModel::Forces) {
		std::string fluids =
			TextFormat("Fluid forces: %s, %zu particles in %.2f ms",
					   status.fluidsReason.c_str(), status.fluidsParticles,
					   status.fluidsMs);
		if (modes.compareFluids)
			fluids += TextFormat(", CPU/GPU max diff %.4f of RMS",
								 status.fluidsCompare);
		lines.push_back(fluids);
		std::string pressure = TextFormat("Pressure: %s, %zu cells in %.2f ms",
										  status.pressureReason.c_str(),
										  status.pressureCells, timings.pressure);
		if (modes.compareFluids)
			pressure += TextFormat(", CPU/GPU max diff %.3f of max p",
								   status.pressureCompare);
		lines.push_back(pressure);
	}
	lines.push_back(TextFormat("Scan: %s, %.2f ms", status.scanReason.c_str(),
							   timings.scan));
	lines.push_back(TextFormat("Reactions: %s, %.2f ms",
							   status.reactionsReason.c_str(),
							   timings.reactions));
	const std::vector<World::Body> &bodies = frame.world.getBodies();
	std::size_t						largest = 0;
	for (const World::Body &body : bodies) largest = std::max(largest, body.cells);
	lines.push_back(TextFormat("Bodies: %zu (largest %zu cells), %s, %.2f ms",
							   bodies.size(), largest,
							   status.bodiesReason.c_str(), timings.bodies));
	return lines;
}

std::string Hud::gravityText(const Frame &frame) const {
	const Settings::Gravity &gravity = frame.settings.gravity;
	std::string				 text = "Gravity:";
	if (gravity.uniform && gravity.uniformStrength > 0.0f)
		text += TextFormat(" uniform %.0f", gravity.uniformStrength);
	if (gravity.nbody && frame.world.getComputeStatus().gpuTree)
		text += TextFormat(" n-body (tree built on the GPU, %zu samples)",
						   frame.world.getFieldEvaluations());
	else if (gravity.nbody)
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
	std::vector<std::string> lines = {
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
		TextFormat("Tick %.2f ms: gravity %.2f bodies %.2f scan %.2f heat %.2f "
				   "reactions %.2f settle %.2f",
				   frame.world.getTimings().total,
				   frame.world.getTimings().gravity,
				   frame.world.getTimings().bodies,
				   frame.world.getTimings().scan, frame.world.getTimings().heat,
				   frame.world.getTimings().reactions,
				   frame.world.getTimings().settle),
		TextFormat("%s help  %s pause  %s settings  %s undo  %s/%s save/load",
				   frame.settings.keys.spec(Keymap::Action::Help).c_str(),
				   frame.settings.keys.spec(Keymap::Action::Pause).c_str(),
				   frame.settings.keys.spec(Keymap::Action::Settings).c_str(),
				   frame.settings.keys.spec(Keymap::Action::Undo).c_str(),
				   frame.settings.keys.spec(Keymap::Action::QuickSave).c_str(),
				   frame.settings.keys.spec(Keymap::Action::QuickLoad).c_str()),
	};
	const std::vector<std::string> compute = computeLines(frame);
	lines.insert(lines.end() - 2, compute.begin(), compute.end());
	int measured = 0;
	for (const std::string &line : lines)
		measured = std::max(measured, MeasureText(line.c_str(), _fontSize));
	const int wanted = (measured + _widthStep - 1) / _widthStep * _widthStep;
	if (wanted >= _overlayWidth) {
		_overlayWidth = wanted;
		_overlayShrink = 0.0f;
	} else if ((_overlayShrink += GetFrameTime()) > _shrinkAfter) {
		_overlayWidth = wanted;
		_overlayShrink = 0.0f;
	}
	const int	width = _overlayWidth;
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
	case Settings::BrushTool::Inspect:
		brush = "Inspect";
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
	case Settings::RenderMode::Body:
		title = "A colour per body   Dark: loose";
		break;
	case Settings::RenderMode::Pressure:
		title = "Liquid pressure (sqrt)   Dark: not liquid";
		low = "0";
		high = TextFormat("%.0f", Heatmap::maxPressure);
		break;
	case Settings::RenderMode::Force:
		title = "Neighbour force (sqrt)   Dark: none";
		low = "0";
		high = TextFormat("%.0f cells/s2", Heatmap::maxForce);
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
	if (mode == Settings::RenderMode::Sleeping ||
		mode == Settings::RenderMode::Body)
		return *this;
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
