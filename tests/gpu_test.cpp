// GPU path checks, headless (no window): the compute walk against the CPU
// walk, the SSBO limit fallback, and a world stepped with the GPU field.
// `make gputest`. Exits 0 with a note when there is no GPU compute.
#include "GpuGravity.hpp"
#include "GpuFluids.hpp"
#include "GpuHeat.hpp"
#include "GpuTree.hpp"
#include "HeadlessGL.hpp"
#include "World.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

static int fails = 0;
#define CHECK(c, ...)                                                          \
	do {                                                                       \
		if (!(c)) {                                                            \
			++fails;                                                           \
			std::printf("FAIL %s:%d ", __FILE__, __LINE__);                    \
			std::printf(__VA_ARGS__);                                          \
			std::printf("\n");                                                 \
		}                                                                      \
	} while (0)

int main() {
	HeadlessGL context;
	if (!context.ready()) {
		std::printf("no GPU compute here, skipped\n");
		return 0;
	}
	std::printf("renderer: %s\n", context.renderer());
	GpuGravity gpu;
	CHECK(gpu.isReady(), "shader: %s", gpu.getError().c_str());
	if (!gpu.isReady()) return 1;
	std::printf("SSBO limit %zu MB\n", gpu.getMaxBlockBytes() >> 20);

	{ // the GPU walk matches the CPU walk
		Random r(3);
		std::vector<GravityField::Mass> masses;
		for (int by = -60; by < 60; ++by)
			for (int bx = -60; bx < 60; ++bx)
				if (bx * bx + by * by < 3600 && r.chance(0.6f))
					masses.push_back({5000.0 + bx * 4 + r.range(0, 4),
									  -3000.0 + by * 4 + r.range(0, 4),
									  r.range(0.3f, 3)});
		const std::vector<GravityField::Mass> attractors = {{5100, -3100, 5000}};
		GravityField field(4);
		field.build(masses, attractors, {8, 0.6f, 3});
		std::vector<FieldEvaluator::Point> points;
		std::vector<std::pair<double, double>> where;
		for (int i = 0; i < 20000; ++i) {
			const double x = 5000 + r.range(-500, 500), y = -3000 + r.range(-500, 500);
			where.emplace_back(x, y);
			points.push_back({static_cast<float>(x - field.getOriginX()),
							  static_cast<float>(y - field.getOriginY())});
		}
		std::vector<GravityField::Sample> samples;
		std::string						  reason;
		CHECK(gpu.evaluate(field, points, samples, reason), "evaluate: %s", reason.c_str());
		double rms = 0, worst = 0, worstPhi = 0;
		std::vector<GravityField::Sample> cpu;
		for (auto [x, y] : where) cpu.push_back(field.at(x, y));
		for (auto &s : cpu) rms += s.x * s.x + s.y * s.y;
		rms = std::sqrt(rms / cpu.size());
		for (std::size_t i = 0; i < cpu.size() && i < samples.size(); ++i) {
			worst = std::max(worst, std::hypot(samples[i].x - cpu[i].x, samples[i].y - cpu[i].y) / rms);
			worstPhi = std::max(worstPhi, std::abs(samples[i].potential - cpu[i].potential) /
											  std::abs(static_cast<double>(cpu[i].potential)));
		}
		std::printf("gpu vs cpu: %zu masses, %zu nodes, %zu points, worst force diff %.5f%% of rms, potential %.5f%%, %.2f ms\n",
					masses.size(), field.getNodes().size(), points.size(), worst * 100, worstPhi * 100, gpu.getLastMs());
		CHECK(samples.size() == points.size() && worst < 1e-3 && worstPhi < 1e-4, "GPU and CPU disagree");
		// Empty point list and an attractor-only field still work.
		GravityField lone(4);
		lone.build({}, attractors, {8, 0.6f, 3});
		CHECK(gpu.evaluate(lone, {}, samples, reason) && samples.empty(), "empty evaluate");
		CHECK(gpu.evaluate(lone, {{5100 - 10, -3100}}, samples, reason) && samples[0].x > 0 && std::abs(samples[0].x - lone.at(5090, -3100).x) < 1e-3f, "attractor-only field");
	}
	{ // a world stepped with the GPU field behaves like the CPU one
		MaterialRegistry m;
		Settings		 s;
		s.world.width = 256; s.world.height = 256; s.world.preset = 0;
		s.gravity.uniform = false; s.gravity.nbody = true;
		s.compute.gravityField = s.compute.gravityTree = s.compute.heat = 2; s.compute.compareGravity = s.compute.compareHeat = true;
		World w(s.world, m);
		w.setFieldEvaluator(&gpu);
		const std::size_t sand = m.find("Sand"), stone = m.find("Stone");
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x) {
				const double d = std::hypot(x + .5 - 128, y + .5 - 128);
				if (d < 20) w.spawn(stone, x, y, false);
				else if (d < 40 || (d > 70 && d < 74)) w.spawn(sand, x, y, false);
			}
		float worstCompare = 0;
		int	  gpuTicks = 0;
		for (int t = 0; t < 900; ++t) {
			w.step(1.f / 60, s);
			worstCompare = std::max(worstCompare, w.getComputeStatus().compareError);
			gpuTicks += w.getComputeStatus().usedGpu;
		}
		double outer = 0;
		for (std::size_t i = 0; i < w.getParticleCount(); ++i)
			outer = std::max(outer, std::hypot(w.particle(i).x + .5 - 128, w.particle(i).y + .5 - 128));
		std::printf("world on gpu: %d of 900 ticks on the GPU, worst compare diff %.5f%%, outer radius %.1f, status \"%s\"\n",
					gpuTicks, worstCompare * 100, outer, w.getComputeStatus().reason.c_str());
		// The GPU builds its own tree (LBVH), so it differs from the CPU
		// quadtree by the Barnes-Hut error, not by rounding.
		CHECK(gpuTicks > 0 && worstCompare < 0.1 && outer < 56, "GPU world wrong");
	}
	{ // buffers above the SSBO limit: the world falls back to the CPU and says why
		GpuGravity small;
		small.limitBlockBytes(1024);
		MaterialRegistry m;
		Settings		 s;
		s.world.width = 256; s.world.height = 256; s.world.preset = 0;
		s.gravity.uniform = false; s.gravity.nbody = true; s.compute.gravityField = s.compute.gravityTree = 2;
		World w(s.world, m);
		w.setFieldEvaluator(&small);
		for (int y = 100; y < 140; ++y)
			for (int x = 100; x < 140; ++x) w.spawn(m.find("Sand"), x, y, false);
		w.step(1.f / 60, s);
		std::printf("ssbo limit: \"%s\"\n", w.getComputeStatus().reason.c_str());
		CHECK(!w.getComputeStatus().usedGpu &&
				  w.getComputeStatus().reason.find("SSBO") != std::string::npos,
			  "no fallback over the SSBO limit");
		s.compute.gravityField = 1;
		w.step(1.f / 60, s);
		CHECK(!w.getComputeStatus().usedGpu && w.getComputeStatus().reason == "CPU (chosen)", "CPU choice ignored");
	}
	{ // M7: the field, tree and heat switches act on their own simulation only
		GpuHeat			 heat;
		MaterialRegistry m;
		const std::size_t sand = m.find("Sand"), water = m.find("Water");
		const auto run = [&](std::size_t field, std::size_t tree, std::size_t heatMode) {
			Settings s;
			s.world.width = 256; s.world.height = 256; s.world.preset = 0;
			s.gravity.uniform = false; s.gravity.nbody = true;
			s.compute.gravityField = field; s.compute.gravityTree = tree; s.compute.heat = heatMode;
			World w(s.world, m);
			w.setFieldEvaluator(&gpu);
			w.setHeatEvaluator(&heat);
			for (int y = 90; y < 166; ++y)
				for (int x = 90; x < 166; ++x) { w.spawn(y < 128 ? sand : water, x, y, false); if ((x + y) % 23 == 0) w.addHeat(x, y, 500); }
			for (int t = 0; t < 3; ++t) w.step(1.f / 60, s);
			const World::ComputeStatus st = w.getComputeStatus();
			std::printf("switches field %zu tree %zu heat %zu: field \"%s\" tree \"%s\" heat \"%s\"\n", field, tree, heatMode, st.reason.c_str(), st.treeReason.c_str(), st.heatReason.c_str());
			return st;
		};
		World::ComputeStatus st = run(2, 1, 1);
		CHECK(st.usedGpu && !st.gpuTree && st.treeReason == "CPU (chosen)" && !st.heatGpu, "GPU field with the CPU tree");
		st = run(1, 2, 2);
		CHECK(!st.usedGpu && st.treeReason == "CPU (the field runs on the CPU)" && st.heatGpu, "CPU field, GPU heat");
		st = run(2, 2, 1);
		CHECK(st.usedGpu && st.gpuTree && st.treeReason == "GPU (LBVH)" && !st.heatGpu && st.heatReason == "CPU (chosen)", "GPU gravity, CPU heat");
	}
	{ // heat on the GPU matches the CPU pass (compare mode keeps the CPU result)
		GpuHeat heat;
		CHECK(heat.isReady(), "heat shader: %s", heat.getError().c_str());
		MaterialRegistry m;
		const std::size_t stone = m.find("Stone"), water = m.find("Water"), sand = m.find("Sand");
		for (int variant = 0; variant < 3; ++variant) {
			Settings s;
			s.world.preset = 0;
			s.world.width = variant == 1 ? 200 : 256; s.world.height = 192;
			if (variant >= 1) { s.world.edgeLeft = 2; s.world.edgeRight = 2; s.world.edgeTop = 1; }
			s.thermal.reactions = false; s.thermal.lapseRate = variant == 2 ? 0.25f : 0.0f;
			s.compute.gravityField = s.compute.gravityTree = s.compute.heat = 2; s.compute.compareGravity = s.compute.compareHeat = true;
			s.gravity.uniform = false; // nothing moves: only heat changes
			World w(s.world, m);
			w.setHeatEvaluator(&heat);
			for (int y = 40; y < 192; ++y)
				for (int x = 0; x < (int)s.world.width; ++x) {
					if ((x / 7 + y / 5) % 4 == 0) continue; // air pockets
					w.spawn(y < 100 ? stone : (x % 3 ? water : sand), x, y, false);
					if ((x * 13 + y * 7) % 29 == 0) w.addHeat(x, y, 900);
				}
			float worst = 0;
			bool  onGpu = false;
			for (int t = 0; t < 120; ++t) {
				w.step(1.f / 60, s);
				worst = std::max(worst, w.getComputeStatus().heatCompare);
				onGpu = onGpu || w.getComputeStatus().heatGpu;
			}
			const char *name[] = {"walls", "wrap, partial chunks", "lapse rate"};
			std::printf("heat gpu vs cpu (%s): %zu particles, worst per-tick diff %.5f C, %.2f ms\n",
						name[variant], w.getComputeStatus().heatParticles, worst, heat.getLastMs());
			CHECK(onGpu && worst < (variant == 2 ? 1.0f : 0.01f), "GPU heat disagrees (%s)", name[variant]);
		}
	}
	{ // fluid forces on the GPU match the CPU pass (M13; compare keeps the CPU result)
		GpuFluids fluids;
		CHECK(fluids.isReady(), "fluid force shader: %s", fluids.getError().c_str());
		MaterialRegistry m;
		const std::size_t stone = m.find("Stone"), water = m.find("Water"), oil = m.find("Oil"),
						  vapour = m.find("Water vapour"), sand = m.find("Sand");
		for (int variant = 0; variant < 3; ++variant) {
			Settings s;
			s.world.preset = 0;
			s.world.width = variant == 1 ? 200 : 256; s.world.height = 192;
			if (variant == 1) { s.world.edgeLeft = 2; s.world.edgeRight = 2; s.world.edgeTop = 1; }
			s.fluids.model = 1; s.thermal.enabled = false; s.thermal.reactions = false;
			s.compute.fluids = 2; s.compute.compareFluids = true;
			World w(s.world, m);
			w.setFluidEvaluator(&fluids);
			for (int y = 40; y < 192; ++y)
				for (int x = 0; x < (int)s.world.width; ++x) {
					if ((x / 9 + y / 6) % 5 == 0) continue; // gaps
					std::size_t mat = y > 170 ? stone : (y > 120 ? water : (y > 90 ? (variant == 2 ? oil : water) : vapour));
					if (variant == 2 && (x * 7 + y * 3) % 23 == 0) mat = sand;
					w.spawn(mat, x, y, false);
				}
			float worst = 0, share = 0;
			bool  onGpu = false;
			for (int t = 0; t < 120; ++t) {
				w.step(1.f / 60, s);
				worst = std::max(worst, w.getComputeStatus().fluidsCompare);
				share = std::max(share, w.getComputeStatus().fluidsMismatch);
				onGpu = onGpu || w.getComputeStatus().fluidsGpu;
			}
			const char *name[] = {"walls", "wrap, partial chunks", "oil, sand, gas"};
			std::printf("fluid forces gpu vs cpu (%s): %zu particles, worst diff %.6f of RMS, worst share differing %.6f, %.2f ms\n",
						name[variant], w.getComputeStatus().fluidsParticles, worst, share, fluids.getLastMs());
			// A neighbour within rounding of one cell may take the other side
			// of the force law's step on the GPU: isolated outliers are fine.
			CHECK(onGpu && share < 1e-3f, "GPU fluid forces disagree (%s): %f of particles", name[variant], share);
		}
	}
	{ // liquid pressure on the GPU (M13 stage 2): depth pressure in a still pool, a U-tube levels
		GpuFluids fluids;
		MaterialRegistry m;
		const std::size_t water = m.find("Water"), stone = m.find("Stone");
		{
			Settings s; s.world.preset = 0; s.world.width = 64; s.world.height = 32;
			s.fluids.model = 1; s.thermal.enabled = false; s.thermal.reactions = false; s.atmosphere.enabled = false;
			s.compute.fluids = 2; s.time.particleSleep = false;
			World w(s.world, m); w.setFluidEvaluator(&fluids);
			for (int y = 12; y < 32; ++y) for (int x = 0; x < 64; ++x) w.spawn(water, x, y, false);
			for (int t = 0; t < 600; ++t) w.step(1.f / 60, s);
			const float p10 = w.pressureAt(32, 21), p20 = w.pressureAt(32, 31);
			std::printf("gpu pressure, still pool: p at depth 10 / 20 = %.1f / %.1f (rho g d 500 / 1000), %s, water %zu\n",
						p10, p20, w.getComputeStatus().pressureReason.c_str(), w.getParticleCount());
			CHECK(w.getComputeStatus().pressureGpu && std::fabs(p10 - 500) < 50 && std::fabs(p20 - 1000) < 75 && w.getParticleCount() == 1280,
				  "GPU pressure not hydrostatic: %f %f", p10, p20);
		}
		{
			Settings s; s.world.preset = 0; s.world.width = 64; s.world.height = 72;
			s.fluids.model = 1; s.thermal.enabled = false; s.thermal.reactions = false; s.atmosphere.enabled = false;
			s.compute.fluids = 2; s.time.threads = 1;
			World w(s.world, m); w.setFluidEvaluator(&fluids);
			for (int y = 8; y < 72; ++y) for (int x = 0; x < 64; ++x) {
				const bool arms = y >= 16 && y <= 63 && ((x >= 8 && x <= 15) || (x >= 40 && x <= 47));
				const bool channel = y >= 64 && y <= 67 && x >= 8 && x <= 47;
				if (!arms && !channel) w.spawn(stone, x, y, false); }
			for (int y = 24; y <= 67; ++y) for (int x = 8; x <= 47; ++x) if (!w.particleAt(x, y) && (x <= 15 || y >= 64)) w.spawn(water, x, y, false);
			for (int t = 0; t < 900; ++t) w.step(1.f / 60, s);
			const auto level = [&](int x0, int x1) { int n = 0; for (int y = 16; y <= 63; ++y) for (int x = x0; x <= x1; ++x) { const Particle *p = w.particleAt(x, y); n += p && p->material == water; } return n / 8.0; };
			const double left = level(8, 15), right = level(40, 47);
			std::printf("gpu pressure, u-tube: left %.1f right %.1f rows after 15 s\n", left, right);
			CHECK(std::fabs(left - right) <= 2.0, "GPU pressure u-tube doesn't level: %.1f vs %.1f", left, right);
		}
	}
	{ // the tree built on the GPU (LBVH) against the direct sum
		GpuTree tree;
		CHECK(tree.isReady(), "tree shaders: %s", tree.getError().c_str());
		Random r(11);
		for (int size : {1, 2, 3, 1000, 70000}) {
			std::vector<GravityField::Mass> masses;
			double total = 0;
			const int side = static_cast<int>(std::sqrt(size * 1.3)) + 1;
			for (int by = 0; by < side && (int)masses.size() < size; ++by)
				for (int bx = 0; bx < side && (int)masses.size() < size; ++bx) {
					masses.push_back({2000.0 + bx * 4 + r.range(0, 4), -900.0 + by * 4 + r.range(0, 4), r.range(0.5f, 3)});
					total += masses.back().mass;
				}
			if (size == 3) masses[2] = masses[1]; // two masses at the same spot
			if (size == 3) total = masses[0].mass + 2.0 * masses[1].mass;
			for (float theta : {0.1f, 0.6f}) {
				const GravityField::Params params{8, theta, 3};
				GravityField exact(4);
				exact.build(masses, {}, params);
				std::vector<FieldEvaluator::Point> points;
				std::vector<std::pair<double, double>> where;
				for (int i = 0; i < 400; ++i) {
					const double x = 2000 + r.range(-300, side * 4 + 300), y = -900 + r.range(-300, side * 4 + 300);
					where.emplace_back(x, y);
					points.push_back({static_cast<float>(x - 2000), static_cast<float>(y + 900)});
				}
				std::vector<GravityField::Sample> samples;
				std::string reason;
				const bool ok = tree.evaluate(masses, {}, params, 2000, -900, points, samples, reason);
				CHECK(ok, "gpu tree: %s", reason.c_str());
				if (!ok) continue;
				const GpuTree::Root root = tree.readRoot();
				double rms = 0, worst = 0, mean = 0, cpuWorst = 0, cpuMean = 0;
				std::vector<GravityField::Sample> direct;
				for (auto [x, y] : where) direct.push_back(exact.direct(x, y, masses));
				for (auto &d : direct) rms += d.x * d.x + d.y * d.y;
				rms = std::sqrt(rms / direct.size());
				for (std::size_t i = 0; i < direct.size(); ++i) {
					const double e = std::hypot(samples[i].x - direct[i].x, samples[i].y - direct[i].y) / rms;
					worst = std::max(worst, e); mean += e / direct.size();
					const GravityField::Sample quad = exact.at(where[i].first, where[i].second);
					const double q = std::hypot(quad.x - direct[i].x, quad.y - direct[i].y) / rms;
					cpuWorst = std::max(cpuWorst, q); cpuMean += q / direct.size();
				}
				if (theta > 0.5f || size > 1000)
					std::printf("gpu tree: %zu masses theta %.1f: root mass %.1f (sum %.1f), force error mean %.3f%% worst %.3f%% of rms (cpu quadtree %.3f%% / %.3f%%), %.2f ms\n",
								masses.size(), theta, root.mass, total, mean * 100, worst * 100, cpuMean * 100, cpuWorst * 100, tree.getLastMs());
				CHECK(masses.size() < 2 || std::abs(root.mass - total) < 1e-3 * total, "root mass %.3f != %.3f", root.mass, total);
				// As accurate as the CPU quadtree's own approximation.
				CHECK(theta < 0.2f ? worst < 0.003
								   : (mean <= std::max(1.5 * cpuMean, 0.005) && worst <= std::max(2.0 * cpuWorst, 0.01)),
					  "gpu tree field off (%zu masses, theta %.1f)", masses.size(), theta);
			}
		}
	}
	std::printf(fails ? "%d FAILURES\n" : "all ok\n", fails);
	return fails != 0;
}
