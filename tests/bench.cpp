// Gravity benchmark, headless: a disc planet of N particles with n-body
// gravity, stepped with the field on the CPU (OpenMP) and on the GPU
// (headless EGL, no window). `make bench`. Prints a Markdown table.
#include "GpuGravity.hpp"
#include "GpuHeat.hpp"
#include "GpuFluids.hpp"
#include <memory>
#include "HeadlessGL.hpp"
#include "World.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <omp.h>
#include <string>

struct Result {
	double tick = 0, gravity = 0, field = 0;
	std::size_t samples = 0, nodes = 0, particles = 0;
	bool gpu = false;
};

static Result measure(std::size_t target, Settings::Compute mode, GpuGravity *gpu, int threads = 0) {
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
	s.gravity.bodyMotion = false;
	s.thermal.enabled = false;
	s.thermal.reactions = false;
	s.compute.gravityField = s.compute.gravityTree = s.compute.heat = static_cast<std::size_t>(mode);
	s.time.threads = static_cast<float>(threads);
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

// Body motion only: two disc planets of N particles in all, falling toward
// each other. Average milliseconds of the body phase per tick, finding the
// bodies every `interval` ticks.
static double bodiesOnly(std::size_t target, int interval) {
	MaterialRegistry m;
	Settings		 s;
	const double	 radius = std::sqrt(static_cast<double>(target) / 2.0 / 3.14159265);
	const int		 height = static_cast<int>(std::ceil(radius * 2 + 64)) / 64 * 64 + 64;
	s.world.width = static_cast<float>(height * 3);
	s.world.height = static_cast<float>(height);
	s.world.preset = 0;
	s.world.maxParticles = 4000000;
	s.gravity.uniform = false;
	s.gravity.nbody = true;
	s.gravity.bodyInterval = static_cast<float>(interval);
	s.thermal.enabled = false;
	s.thermal.reactions = false;
	World w(s.world, m);
	const std::size_t sand = m.find("Sand");
	for (const double cx : {height * 0.75, height * 2.25})
		for (int y = 0; y < height; ++y)
			for (int x = static_cast<int>(cx - radius - 1); x <= static_cast<int>(cx + radius + 1); ++x)
				if (std::hypot(x + 0.5 - cx, y + 0.5 - height / 2.0) < radius) w.spawn(sand, x, y, false);
	constexpr int warmup = 3, ticks = 20;
	double		  total = 0.0;
	for (int t = 0; t < warmup + ticks; ++t) {
		w.step(1.f / 60, s);
		if (t >= warmup) total += w.getTimings().bodies;
	}
	return total / ticks;
}

// Heat only: a packed square of stone and water with hot spots, every
// chunk kept warm, nothing moving (no gravity), reactions off.
static double heatOnly(std::size_t target, Settings::Compute mode, GpuHeat *gpu, int threads) {
	MaterialRegistry m;
	Settings		 s;
	const int		 side = static_cast<int>(std::sqrt(static_cast<double>(target)));
	s.world.width = static_cast<float>((side + 63) / 64 * 64);
	s.world.height = s.world.width;
	s.world.preset = 0;
	s.world.maxParticles = 4000000;
	s.gravity.uniform = false;
	s.thermal.reactions = false;
	s.compute.gravityField = s.compute.gravityTree = s.compute.heat = static_cast<std::size_t>(mode);
	s.time.threads = static_cast<float>(threads);
	World w(s.world, m);
	if (gpu) w.setHeatEvaluator(gpu);
	const std::size_t stone = m.find("Stone"), water = m.find("Water");
	for (int y = 0; y < side; ++y)
		for (int x = 0; x < side; ++x) {
			w.spawn((x / 16 + y / 16) % 2 ? stone : water, x, y, false);
			if ((x * 7 + y * 13) % 97 == 0) w.addHeat(x, y, 3000);
		}
	constexpr int warmup = 3, ticks = 12;
	double		  ms = 0;
	for (int t = 0; t < warmup + ticks; ++t) {
		w.wakeAll();
		w.step(1.f / 60, s);
		if (t >= warmup) ms += w.getTimings().heat / ticks;
	}
	return mode == Settings::Compute::Gpu && !w.getComputeStatus().heatGpu ? -1.0 : ms;
}

// Force pass only (M10): a packed square of water with the Forces model,
// every chunk kept awake, nothing moving (no gravity), heat off.
static double forcesOnly(std::size_t target, int threads,
						 FluidEvaluator *gpu = nullptr) {
	MaterialRegistry m;
	Settings		 s;
	const int		 side = static_cast<int>(std::sqrt(static_cast<double>(target)));
	s.world.width = static_cast<float>((side + 63) / 64 * 64);
	s.world.height = s.world.width;
	s.world.preset = 0;
	s.world.maxParticles = 4000000;
	s.gravity.uniform = false;
	s.thermal.enabled = false;
	s.thermal.reactions = false;
	s.fluids.model = 1;
	s.time.threads = static_cast<float>(threads);
	s.compute.fluids = gpu != nullptr ? 2 : 1;
	World w(s.world, m);
	w.setFluidEvaluator(gpu);
	const std::size_t water = m.find("Water");
	Substance::Properties &p = m.edit(water).editProperties();
	p.repulsion = 100.0f;
	p.cohesion = 10.0f;
	for (int y = 0; y < side; ++y)
		for (int x = 0; x < side; ++x) w.spawn(water, x, y, false);
	constexpr int warmup = 3, ticks = 12;
	double		  ms = 0;
	for (int t = 0; t < warmup + ticks; ++t) {
		w.wakeAll();
		w.step(1.f / 60, s);
		if (t >= warmup) ms += w.getTimings().forces / ticks;
	}
	return ms;
}

// Pressure step only (M11): a pool of water filling the world's width
// under uniform gravity with the Forces model, stepped normally with every chunk kept awake.
// Cold is the first tick (p = 0 everywhere); warm the mean of later ticks.
struct PressureResult {
	double coldMs = 0, warmMs = 0, warmCycles = 0;
	int	   coldCycles = 0;
	std::size_t cells = 0;
};

static PressureResult pressureOnly(std::size_t target, int threads,
								   FluidEvaluator *gpu = nullptr) {
	MaterialRegistry m;
	Settings		 s;
	const int		 width = (static_cast<int>(std::sqrt(static_cast<double>(target))) + 63) / 64 * 64;
	const int		 depth = static_cast<int>(target) / width;
	s.world.width = static_cast<float>(width);
	s.world.height = static_cast<float>(depth + 64);
	s.world.preset = 0;
	s.world.maxParticles = 4000000;
	s.thermal.enabled = false;
	s.thermal.reactions = false;
	s.atmosphere.enabled = false;
	s.fluids.model = 1;
	s.time.threads = static_cast<float>(threads);
	s.compute.fluids = gpu != nullptr ? 2 : 1;
	World w(s.world, m);
	w.setFluidEvaluator(gpu);
	const std::size_t water = m.find("Water");
	const int		  height = static_cast<int>(s.world.height);
	for (int y = height - depth; y < height; ++y)
		for (int x = 0; x < width; ++x) w.spawn(water, x, y, false);
	constexpr int  warmup = 20, ticks = 10;
	PressureResult r;
	r.cells = w.getParticleCount();
	for (int t = 0; t < warmup + ticks; ++t) {
		w.wakeAll();
		w.step(1.f / 60, s);
		if (t == 0) {
			r.coldMs = w.getTimings().pressure;
			r.coldCycles = w.getPressureIterations();
		}
		if (t < warmup) continue;
		r.warmMs += w.getTimings().pressure / ticks;
		r.warmCycles += static_cast<double>(w.getPressureIterations()) / ticks;
	}
	return r;
}

static void pressureRows(FluidEvaluator *gpu = nullptr) {
	std::printf("\n| Liquid cells (pressure only) | Cold tick (ms) | V-cycles, cold | Warm tick (ms) | V-cycles, warm | GPU warm tick (ms) |\n");
	std::printf("|---:|---:|---:|---:|---:|---:|\n");
	for (std::size_t n : {10000u, 100000u, 1000000u}) {
		const PressureResult r = pressureOnly(n, 4);
		if (gpu != nullptr)
			std::printf("| %zu | %.2f | %d | %.2f | %.1f | %.2f |\n", r.cells, r.coldMs, r.coldCycles, r.warmMs, r.warmCycles, pressureOnly(n, 4, gpu).warmMs);
		else
			std::printf("| %zu | %.2f | %d | %.2f | %.1f | n/a |\n", r.cells, r.coldMs, r.coldCycles, r.warmMs, r.warmCycles);
		std::fflush(stdout);
	}
}

// `./bench pressure` runs only the pressure rows.
static void forceRows(FluidEvaluator *gpu) {
	std::printf("\n| Water particles (forces only) | Force pass, 1 thread (ms) | Force pass, %d threads (ms) | GPU, packing and readback included (ms) |\n", omp_get_max_threads());
	std::printf("|---:|---:|---:|---:|\n");
	for (std::size_t n : {10000u, 100000u, 1000000u}) {
		const double one = forcesOnly(n, 1), all = forcesOnly(n, 0);
		if (gpu != nullptr)
			std::printf("| %zu | %.2f | %.2f | %.2f |\n", n, one, all, forcesOnly(n, 0, gpu));
		else
			std::printf("| %zu | %.2f | %.2f | n/a |\n", n, one, all);
		std::fflush(stdout);
	}
}

int main(int argc, char **argv) {
	if (argc > 1 && std::string(argv[1]) == "forces") {
		HeadlessGL context;
		std::unique_ptr<GpuFluids> fluids;
		if (context.ready()) fluids = std::make_unique<GpuFluids>();
		forceRows(fluids && fluids->isReady() ? fluids.get() : nullptr);
		return 0;
	}
	if (argc > 1 && std::string(argv[1]) == "pressure") {
		std::printf("Pressure on 4 threads (budget ~2 ms at 100k)\n");
		HeadlessGL context;
		std::unique_ptr<GpuFluids> fluids;
		if (context.ready()) fluids = std::make_unique<GpuFluids>();
		pressureRows(fluids && fluids->isReady() ? fluids.get() : nullptr);
		return 0;
	}
	HeadlessGL				  context;
	std::unique_ptr<GpuGravity> gpu;
	if (context.ready()) gpu = std::make_unique<GpuGravity>();
	const bool hasGpu = gpu && gpu->isReady();
	std::printf("CPU threads: %d, GPU: %s\n\n", omp_get_max_threads(),
				hasGpu ? context.renderer() : "none");
	std::printf("| Particles | Field samples | Tree nodes | Field CPU (ms) | Field GPU (ms) | Gravity phase CPU / GPU (ms) | Whole tick CPU / GPU (ms) | Whole tick, scan on 1 thread (ms) |\n");
	std::printf("|---:|---:|---:|---:|---:|---:|---:|---:|\n");
	for (std::size_t n : {10000u, 100000u, 1000000u}) {
		const Result cpu = measure(n, Settings::Compute::Cpu, nullptr);
		const Result single = measure(n, Settings::Compute::Cpu, nullptr, 1);
		Result		 onGpu;
		if (hasGpu) onGpu = measure(n, Settings::Compute::Gpu, gpu.get());
		const auto value = [&onGpu](double ms) {
			char text[32];
			std::snprintf(text, sizeof(text), "%.2f", ms);
			return onGpu.gpu ? std::string(text) : std::string("n/a");
		};
		std::printf("| %zu | %zu | %zu | %.2f | %s | %.2f / %s | %.1f / %s | %.1f |\n",
					cpu.particles, cpu.samples, cpu.nodes, cpu.field,
					value(onGpu.field).c_str(), cpu.gravity,
					value(onGpu.gravity).c_str(), cpu.tick,
					value(onGpu.tick).c_str(), single.tick);
		std::fflush(stdout);
	}
	std::printf("\n| Particles (two bodies) | Body phase, finding bodies every 10 ticks (ms) | Every tick (ms) |\n");
	std::printf("|---:|---:|---:|\n");
	for (std::size_t n : {10000u, 100000u, 1000000u}) {
		std::printf("| %zu | %.2f | %.2f |\n", n, bodiesOnly(n, 10), bodiesOnly(n, 1));
		std::fflush(stdout);
	}
	std::unique_ptr<GpuHeat> heat;
	if (context.ready()) heat = std::make_unique<GpuHeat>();
	std::printf("\n| Particles (heat only) | Heat, 1 thread (ms) | Heat, %d threads (ms) | Heat, GPU (ms) |\n", omp_get_max_threads());
	std::printf("|---:|---:|---:|---:|\n");
	for (std::size_t n : {10000u, 100000u, 1000000u}) {
		const double one = heatOnly(n, Settings::Compute::Cpu, nullptr, 1);
		const double all = heatOnly(n, Settings::Compute::Cpu, nullptr, 0);
		const double onGpu = heat && heat->isReady() ? heatOnly(n, Settings::Compute::Gpu, heat.get(), 0) : -1.0;
		char gpuText[32] = "n/a";
		if (onGpu >= 0) std::snprintf(gpuText, sizeof(gpuText), "%.2f", onGpu);
		std::printf("| %zu | %.2f | %.2f | %s |\n", n, one, all, gpuText);
		std::fflush(stdout);
	}
	{
		std::unique_ptr<GpuFluids> fluids;
		if (context.ready()) fluids = std::make_unique<GpuFluids>();
		forceRows(fluids && fluids->isReady() ? fluids.get() : nullptr);
	}
	pressureRows();
	return 0;
}
