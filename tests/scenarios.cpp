// M9 baseline scenarios: how gases and liquids behave under the current
// rules, as numbers to compare M10-M12 against. Only invariants are
// checked (no particle lost or doubled); the numbers are recorded.
//   ./scenarios [model] [name]   model: rules or forces (M10)
// Prints "<scenario> t=<s> <metric>=<value> ..." per sample.
#include "World.hpp"
#include "json.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace {

int		  fails = 0;
std::size_t fluidModel = 0; // Settings::Fluids::model for every scenario

struct Scene {
	World	   &world;
	Settings   &settings;
	const char *name;
	double		now = 0.0;
	double		ms = 0.0;
	long		ticks = 0;
};

// Steps until `until` seconds, timing the ticks.
void advance(Scene &scene, double until) {
	const float dt = 1.0f / scene.settings.time.tickRate;
	while (scene.now + 1e-9 < until) {
		const auto start = std::chrono::steady_clock::now();
		scene.world.step(dt, scene.settings);
		scene.ms += std::chrono::duration<double, std::milli>(
						std::chrono::steady_clock::now() - start)
						.count();
		++scene.ticks;
		scene.now += dt;
	}
}

void finish(const Scene &scene, std::size_t expected) {
	const std::size_t count = scene.world.getParticleCount();
	if (expected != 0 && count != expected) {
		++fails;
		std::printf("FAIL %s: %zu particles, expected %zu\n", scene.name, count,
					expected);
	}
	std::printf("%s ms_per_tick=%.3f ticks=%ld\n", scene.name,
				scene.ticks ? scene.ms / scene.ticks : 0.0, scene.ticks);
}

void fill(World &w, std::size_t material, int x0, int y0, int x1, int y1) {
	for (int y = y0; y <= y1; ++y)
		for (int x = x0; x <= x1; ++x) w.spawn(material, x, y, false);
}

std::size_t countIn(const World &w, std::size_t material, int x0, int y0, int x1,
					int y1) {
	std::size_t n = 0;
	for (int y = y0; y <= y1; ++y)
		for (int x = x0; x <= x1; ++x) {
			const Particle *p = w.particleAt(x, y);
			if (p != nullptr && p->material == material) ++n;
		}
	return n;
}

std::size_t countOf(World &w, std::size_t material) {
	std::size_t n = 0;
	for (std::size_t i = 0; i < w.getParticleCount(); ++i)
		if (w.particle(i).material == material) ++n;
	return n;
}

Settings &quiet(Settings &s, int width, int height) {
	s.world.width = static_cast<float>(width);
	s.world.height = static_cast<float>(height);
	s.world.preset = 0;
	s.thermal.enabled = false;
	s.thermal.reactions = false;
	s.fluids.model = fluidModel;
	return s;
}

void sealedBox(const MaterialRegistry &m, bool atmosphere) {
	Settings s;
	quiet(s, 64, 48);
	s.atmosphere.enabled = atmosphere;
	World		w(s.world, m);
	const char *name = atmosphere ? "sealed_atmosphere" : "sealed_no_atmosphere";
	Scene		scene{w, s, name};
	const std::size_t vapour = m.find("Water vapour");
	fill(w, vapour, 0, 40, 63, 47);
	for (const double t : {5.0, 20.0, 60.0}) {
		advance(scene, t);
		double		rowSum = 0.0;
		std::size_t total = 0, rows = 0;
		std::printf("%s t=%.0f bands=", name, t);
		for (int band = 0; band < 6; ++band) {
			const std::size_t n = countIn(w, vapour, 0, band * 8, 63, band * 8 + 7);
			std::printf("%s%zu", band ? "," : "", n);
		}
		for (int y = 0; y < 48; ++y) {
			const std::size_t n = countIn(w, vapour, 0, y, 63, y);
			rowSum += static_cast<double>(n) * y;
			total += n;
			rows += n > 0;
		}
		std::printf(" mean_row=%.1f rows_with_gas=%.2f\n", total ? rowSum / total : 0.0,
					rows / 48.0);
	}
	finish(scene, 512);
}

void leak(const MaterialRegistry &m) {
	Settings s;
	quiet(s, 128, 128);
	World			  w(s.world, m);
	Scene			  scene{w, s, "leak"};
	const std::size_t stone = m.find("Stone"), vapour = m.find("Water vapour");
	// Chamber walls x 32..95, y 40..87; one hole in the ceiling at x 64.
	for (int x = 32; x <= 95; ++x) {
		if (x != 64) w.spawn(stone, x, 40, false);
		w.spawn(stone, x, 87, false);
	}
	for (int y = 41; y <= 86; ++y) {
		w.spawn(stone, 32, y, false);
		w.spawn(stone, 95, y, false);
	}
	fill(w, vapour, 33, 41, 94, 86);
	const std::size_t total = countOf(w, vapour);
	double			  half = -1.0, most = -1.0;
	for (int step = 1; step <= 1200; ++step) {
		const double t = step * 0.1;
		advance(scene, t);
		const std::size_t inside = countIn(w, vapour, 33, 41, 94, 86);
		const double	  out = 1.0 - static_cast<double>(inside) / total;
		if (half < 0 && out >= 0.5) half = t;
		if (most < 0 && out >= 0.9) most = t;
		if (step == 100 || step == 300 || step == 600)
			std::printf("leak t=%.0f outside=%zu of %zu\n", t, total - inside, total);
		if (most >= 0) break;
	}
	std::printf("leak time_50=%s time_90=%s\n",
				half < 0 ? ">120" : std::to_string(half).substr(0, 5).c_str(),
				most < 0 ? ">120" : std::to_string(most).substr(0, 5).c_str());
	finish(scene, total + 64 * 2 + 46 * 2 - 1);
}

void mixing() {
	// The built-in materials plus Tracer, a copy of Water vapour with
	// another colour, so the two gases have exactly the same density.
	MaterialRegistry base;
	const std::string path = "scenarios_materials.json";
	std::string		  error;
	if (!base.save(path, error)) {
		++fails;
		std::printf("FAIL mixing: %s\n", error.c_str());
		return;
	}
	nlohmann::json json;
	{
		std::ifstream in(path);
		in >> json;
	}
	for (const nlohmann::json &material : json.at("materials"))
		if (material.at("name") == "Water vapour") {
			nlohmann::json tracer = material;
			tracer["name"] = "Tracer";
			tracer["color"] = "#D84060";
			json.at("materials").push_back(tracer);
			break;
		}
	{
		std::ofstream out(path);
		out << json.dump(2);
	}
	MaterialRegistry m;
	m.load(path);
	std::remove(path.c_str());
	const std::size_t vapour = m.find("Water vapour"), tracer = m.find("Tracer");
	if (tracer == MaterialRegistry::npos) {
		++fails;
		std::printf("FAIL mixing: Tracer not loaded\n");
		return;
	}
	Settings s;
	quiet(s, 64, 32);
	s.atmosphere.enabled = false;
	s.gravity.uniform = false; // no down: gases drift
	World w(s.world, m);
	Scene scene{w, s, "mixing"};
	fill(w, vapour, 0, 8, 31, 23);
	fill(w, tracer, 32, 8, 63, 23);
	const std::size_t total = countOf(w, tracer);
	for (const double t : {0.0, 5.0, 10.0, 20.0, 40.0}) {
		advance(scene, t);
		std::printf("mixing t=%.0f tracer_left=%.3f\n", t,
					static_cast<double>(countIn(w, tracer, 0, 0, 31, 31)) / total);
	}
	finish(scene, 1024);
}

void plume(const MaterialRegistry &m, const ReactionTable &reactions) {
	Settings s;
	quiet(s, 128, 128);
	s.thermal.enabled = true;
	s.thermal.reactions = true;
	World			  w(s.world, m, &reactions);
	Scene			  scene{w, s, "plume"};
	const std::size_t stone = m.find("Stone"), water = m.find("Water"),
					  vapour = m.find("Water vapour"), cloud = m.find("Cloud");
	fill(w, stone, 0, 124, 127, 127);
	fill(w, water, 0, 104, 127, 123);
	const std::size_t total = w.countWater();
	for (const double t : {10.0, 20.0, 30.0}) {
		while (scene.now + 1e-9 < t) {
			// Heat the middle of the floor, short of melting it.
			for (int y = 124; y <= 125; ++y)
				for (int x = 56; x <= 71; ++x) {
					const Particle *p = w.particleAt(x, y);
					if (p != nullptr && p->temperature < 500.0f) w.addHeat(x, y, 30.0f);
				}
			advance(scene, scene.now + 1.0 / s.time.tickRate);
		}
		double		sum = 0.0, sum2 = 0.0;
		std::size_t n = 0;
		int			highest = 128;
		for (int y = 0; y < 104; ++y)
			for (int x = 0; x < 128; ++x) {
				const Particle *p = w.particleAt(x, y);
				if (p == nullptr || p->material != vapour) continue;
				sum += x;
				sum2 += static_cast<double>(x) * x;
				++n;
				highest = std::min(highest, y);
			}
		const double mean = n ? sum / n : 0.0;
		std::printf("plume t=%.0f vapour=%zu cloud=%zu highest_row=%d width_sd=%.1f\n",
					t, countOf(w, vapour), countOf(w, cloud), n ? highest : -1,
					n ? std::sqrt(std::max(0.0, sum2 / n - mean * mean)) : 0.0);
	}
	if (w.countWater() != total) {
		++fails;
		std::printf("FAIL plume: water %zu -> %zu\n", total, w.countWater());
	}
	finish(scene, 0);
}

void uTube(const MaterialRegistry &m) {
	Settings s;
	quiet(s, 64, 96);
	World			  w(s.world, m);
	Scene			  scene{w, s, "u_tube"};
	const std::size_t stone = m.find("Stone"), water = m.find("Water");
	// Inside: left arm x 8..15 and right arm x 40..47 for y 16..79, joined
	// by a channel x 8..47, y 80..87. Stone everywhere else below y 8.
	const auto inside = [](int x, int y) {
		const bool arms = y >= 16 && y <= 79 && ((x >= 8 && x <= 15) || (x >= 40 && x <= 47));
		const bool channel = y >= 80 && y <= 87 && x >= 8 && x <= 47;
		return arms || channel;
	};
	for (int y = 8; y < 96; ++y)
		for (int x = 0; x < 64; ++x)
			if (!inside(x, y)) w.spawn(stone, x, y, false);
	fill(w, water, 8, 32, 15, 79);
	fill(w, water, 8, 80, 47, 87);
	const std::size_t total = w.getParticleCount();
	for (const double t : {0.0, 5.0, 10.0, 20.0, 40.0, 60.0}) {
		advance(scene, t);
		const double left = countIn(w, water, 8, 16, 15, 79) / 8.0;
		const double right = countIn(w, water, 40, 16, 47, 79) / 8.0;
		std::printf("u_tube t=%.0f left=%.1f right=%.1f difference=%.1f\n", t, left,
					right, left - right);
	}
	finish(scene, total);
}

void damBreak(const MaterialRegistry &m) {
	Settings s;
	quiet(s, 200, 64);
	World			  w(s.world, m);
	Scene			  scene{w, s, "dam_break"};
	const std::size_t water = m.find("Water");
	fill(w, water, 0, 16, 39, 63);
	const auto front = [&] {
		int x = -1;
		for (int c = 0; c < 200; ++c) {
			const Particle *p = w.particleAt(c, 63);
			if (p != nullptr && p->material == water) x = c;
		}
		return x;
	};
	double lastT = 0.0;
	int	   last = front();
	for (const double t : {0.5, 1.0, 2.0, 4.0}) {
		advance(scene, t);
		const int x = front();
		std::printf("dam_break t=%.1f front=%d speed=%.1f\n", t, x,
					(x - last) / (t - lastT));
		last = x;
		lastT = t;
	}
	finish(scene, 40 * 48);
}

void waterfall(const MaterialRegistry &m) {
	Settings s;
	quiet(s, 160, 96);
	World			  w(s.world, m);
	Scene			  scene{w, s, "waterfall"};
	const std::size_t stone = m.find("Stone"), water = m.find("Water");
	fill(w, stone, 0, 48, 39, 51);
	for (const double t : {2.0, 5.0, 10.0}) {
		while (scene.now + 1e-9 < t) {
			// Close to the ledge's end: thin water far from a drop barely
			// moves under the rules (a finding in itself; see the roadmap).
			for (int x = 32; x < 36; ++x) w.spawn(water, x, 47, false);
			advance(scene, scene.now + 1.0 / s.time.tickRate);
		}
		// The falling stream's reach at mid-height, past the ledge's end.
		double		sum = 0.0;
		std::size_t n = 0;
		for (int y = 62; y <= 66; ++y)
			for (int x = 40; x < 160; ++x) {
				const Particle *p = w.particleAt(x, y);
				if (p != nullptr && p->material == water) {
					sum += x - 40;
					++n;
				}
			}
		std::printf("waterfall t=%.0f stream_cells=%zu reach=%.1f water=%zu\n", t, n,
					n ? sum / n : -1.0, countOf(w, water));
	}
	finish(scene, 0);
}

void drop(const MaterialRegistry &m) {
	Settings s;
	quiet(s, 64, 160);
	World			  w(s.world, m);
	Scene			  scene{w, s, "drop"};
	const std::size_t water = m.find("Water");
	for (int y = 10; y <= 30; ++y)
		for (int x = 22; x <= 42; ++x)
			if (std::hypot(x + 0.5 - 32.0, y + 0.5 - 20.0) < 10.0)
				w.spawn(water, x, y, false);
	const std::size_t total = w.getParticleCount();
	for (const double t : {0.25, 0.5, 1.0}) {
		advance(scene, t);
		// 8-connected clusters of water.
		std::vector<int>				 seen(64 * 160, 0);
		std::size_t						 clusters = 0, largest = 0;
		int								 minX = 64, maxX = -1;
		std::vector<std::pair<int, int>> stack;
		for (int y = 0; y < 160; ++y)
			for (int x = 0; x < 64; ++x) {
				const Particle *p = w.particleAt(x, y);
				if (p == nullptr || p->material != water || seen[y * 64 + x]) continue;
				++clusters;
				std::size_t size = 0;
				stack.assign(1, {x, y});
				seen[y * 64 + x] = 1;
				while (!stack.empty()) {
					const auto [cx, cy] = stack.back();
					stack.pop_back();
					++size;
					minX = std::min(minX, cx);
					maxX = std::max(maxX, cx);
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx) {
							const int nx = cx + dx, ny = cy + dy;
							if (nx < 0 || ny < 0 || nx >= 64 || ny >= 160 || seen[ny * 64 + nx])
								continue;
							const Particle *q = w.particleAt(nx, ny);
							if (q == nullptr || q->material != water) continue;
							seen[ny * 64 + nx] = 1;
							stack.push_back({nx, ny});
						}
				}
				largest = std::max(largest, size);
			}
		std::printf("drop t=%.2f clusters=%zu largest_share=%.2f width=%d\n", t, clusters,
					static_cast<double>(largest) / total, maxX - minX + 1);
	}
	finish(scene, total);
}

void lavaWater(const MaterialRegistry &m, const ReactionTable &reactions) {
	Settings s;
	quiet(s, 160, 64);
	s.thermal.enabled = true;
	s.thermal.reactions = true;
	World			  w(s.world, m, &reactions);
	Scene			  scene{w, s, "lava_water"};
	const std::size_t lava = m.find("Lava"), water = m.find("Water"),
					  stone = m.find("Stone"), vapour = m.find("Water vapour");
	fill(w, lava, 0, 44, 79, 63);
	fill(w, water, 80, 44, 159, 63);
	for (const double t : {2.0, 5.0, 10.0}) {
		advance(scene, t);
		int front = -1;
		for (std::size_t i = 0; i < w.getParticleCount(); ++i)
			if (w.particle(i).material == lava) front = std::max(front, w.particle(i).x);
		std::printf("lava_water t=%.0f stone=%zu vapour=%zu lava=%zu lava_front=%d\n", t,
					countOf(w, stone), countOf(w, vapour), countOf(w, lava),
					front < 0 ? -1 : front - 79);
	}
	finish(scene, 0);
}

} // namespace

int main(int argc, char **argv) {
	const char *model = argc > 1 ? argv[1] : "rules";
	const char *only = argc > 2 ? argv[2] : nullptr;
	if (std::strcmp(model, "rules") == 0)
		fluidModel = 0;
	else if (std::strcmp(model, "forces") == 0)
		fluidModel = 1;
	else {
		std::printf("unknown model \"%s\" (rules or forces)\n", model);
		return 1;
	}
	std::printf("model=%s\n", model);
	MaterialRegistry m;
	ReactionTable	 reactions(m);
	const auto wanted = [only](const char *name) {
		return only == nullptr || std::strcmp(only, name) == 0;
	};
	if (wanted("sealed")) {
		sealedBox(m, true);
		sealedBox(m, false);
	}
	if (wanted("leak")) leak(m);
	if (wanted("mixing")) mixing();
	if (wanted("plume")) plume(m, reactions);
	if (wanted("u_tube")) uTube(m);
	if (wanted("dam_break")) damBreak(m);
	if (wanted("waterfall")) waterfall(m);
	if (wanted("drop")) drop(m);
	if (wanted("lava_water")) lavaWater(m, reactions);
	std::printf(fails ? "%d FAILURES\n" : "all ok\n", fails);
	return fails ? 1 : 0;
}
