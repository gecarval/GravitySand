// Gravity benchmark, headless: a disc planet of N particles with n-body
// gravity, stepped with the field on the CPU (OpenMP) and on the GPU
// (headless EGL, no window). `make bench`. Prints a Markdown table.
#include "GpuGravity.hpp"
#include "HeadlessGL.hpp"
#include "World.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <omp.h>

struct Result {
	double tick = 0, gravity = 0, field = 0;
	std::size_t samples = 0, nodes = 0, particles = 0;
	bool gpu = false;
};

static Result measure(std::size_t target, Settings::Compute mode, GpuGravity *gpu) {
	MaterialRegistry m;
	Settings		 s;
	const double	 radius = std::sqrt(static_cast<double>(target) / 3.14159265);
	const int		 size = static_cast<int>(std::ceil(radius * 2 + 64)) / 64 * 64 + 64;
	s.world.width = static_cast<float>(size);
	s.world.height = static_cast<float>(size);
	s.world.preset = 0;
	s.world.maxParticles = 4000000;
	s.gravity.uniform = false;
	s.gravity.nbody = true;
	s.thermal.enabled = false;
	s.thermal.reactions = false;
	s.debug.compute = static_cast<std::size_t>(mode);
	World w(s.world, m);
	if (gpu) w.setFieldEvaluator(gpu);
	const std::size_t sand = m.find("Sand"), stone = m.find("Stone");
	const double	  c = size / 2.0;
	for (int y = 0; y < size; ++y)
		for (int x = 0; x < size; ++x) {
			const double d = std::hypot(x + 0.5 - c, y + 0.5 - c);
			if (d < radius) w.spawn(d < radius * 0.5 ? stone : sand, x, y, false);
		}
	constexpr int warmup = 3, ticks = 12;
	Result		  r;
	for (int t = 0; t < warmup + ticks; ++t) {
		w.wakeAll(); // worst case: every chunk awake, every field sampled
		const auto start = std::chrono::steady_clock::now();
		w.step(1.f / 60, s);
		const double ms = std::chrono::duration<double, std::milli>(
							  std::chrono::steady_clock::now() - start)
							  .count();
		if (t < warmup) continue;
		r.tick += ms / ticks;
		r.gravity += w.getTimings().gravity / ticks;
		r.field += w.getComputeStatus().ms / ticks;
	}
	r.samples = w.getComputeStatus().samples;
	r.nodes = w.getGravityField().getNodes().size();
	r.particles = w.getParticleCount();
	r.gpu = w.getComputeStatus().usedGpu;
	return r;
}

int main() {
	HeadlessGL				  context;
	std::unique_ptr<GpuGravity> gpu;
	if (context.ready()) gpu = std::make_unique<GpuGravity>();
	const bool hasGpu = gpu && gpu->isReady();
	std::printf("CPU threads: %d, GPU: %s\n\n", omp_get_max_threads(),
				hasGpu ? context.renderer() : "none");
	std::printf("| Particles | Field samples | Tree nodes | Field CPU (ms) | Field GPU (ms) | Gravity phase CPU / GPU (ms) | Whole tick CPU / GPU (ms) |\n");
	std::printf("|---:|---:|---:|---:|---:|---:|---:|\n");
	for (std::size_t n : {10000u, 100000u, 1000000u}) {
		const Result cpu = measure(n, Settings::Compute::Cpu, nullptr);
		Result		 onGpu;
		if (hasGpu) onGpu = measure(n, Settings::Compute::Gpu, gpu.get());
		const auto value = [&onGpu](double ms) {
			char text[32];
			std::snprintf(text, sizeof(text), "%.2f", ms);
			return onGpu.gpu ? std::string(text) : std::string("n/a");
		};
		std::printf("| %zu | %zu | %zu | %.2f | %s | %.2f / %s | %.1f / %s |\n",
					cpu.particles, cpu.samples, cpu.nodes, cpu.field,
					value(onGpu.field).c_str(), cpu.gravity,
					value(onGpu.gravity).c_str(), cpu.tick,
					value(onGpu.tick).c_str());
		std::fflush(stdout);
	}
	return 0;
}
