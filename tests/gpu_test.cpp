// GPU path checks, headless (no window): the compute walk against the CPU
// walk, the SSBO limit fallback, and a world stepped with the GPU field.
// `make gputest`. Exits 0 with a note when there is no GPU compute.
#include "GpuGravity.hpp"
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
		s.debug.compute = 2; s.debug.compareCompute = true;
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
		CHECK(gpuTicks > 0 && worstCompare < 1e-3 && outer < 56, "GPU world wrong");
	}
	{ // buffers above the SSBO limit: the world falls back to the CPU and says why
		GpuGravity small;
		small.limitBlockBytes(1024);
		MaterialRegistry m;
		Settings		 s;
		s.world.width = 256; s.world.height = 256; s.world.preset = 0;
		s.gravity.uniform = false; s.gravity.nbody = true; s.debug.compute = 2;
		World w(s.world, m);
		w.setFieldEvaluator(&small);
		for (int y = 100; y < 140; ++y)
			for (int x = 100; x < 140; ++x) w.spawn(m.find("Sand"), x, y, false);
		w.step(1.f / 60, s);
		std::printf("ssbo limit: \"%s\"\n", w.getComputeStatus().reason.c_str());
		CHECK(!w.getComputeStatus().usedGpu &&
				  w.getComputeStatus().reason.find("SSBO") != std::string::npos,
			  "no fallback over the SSBO limit");
		s.debug.compute = 1;
		w.step(1.f / 60, s);
		CHECK(!w.getComputeStatus().usedGpu && w.getComputeStatus().reason == "CPU (chosen)", "CPU choice ignored");
	}
	std::printf(fails ? "%d FAILURES\n" : "all ok\n", fails);
	return fails != 0;
}
