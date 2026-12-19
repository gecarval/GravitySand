// N-body performance scenes (M8.5): ms per tick by phase.
//   ./scenes                       every scene at 4 sizes, as a table
//   ./scenes <scene> <radius> <ticks>   one run, one JSON line
// Scenes: solids (stone planet, sand moon, water drop), mixed (stone planet,
// vapour cloud, sand moon), gas (two vapour clouds, no bodies).
// SCENES_THREADS=1 runs single-threaded (callgrind uses it).
#include "World.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

void disk(World &w, std::size_t material, double cx, double cy, double r) {
	for (int y = int(cy - r - 1); y <= int(cy + r + 1); ++y)
		for (int x = int(cx - r - 1); x <= int(cx + r + 1); ++x)
			if (std::hypot(x + .5 - cx, y + .5 - cy) < r) w.spawn(material, x, y, false);
}

struct Result {
	std::size_t	   particles = 0;
	std::size_t	   bodies = 0;
	std::size_t	   awake = 0;
	float		   worst = 0.0f; // slowest tick (a hitch the average hides)
	World::Timings ms{};
};

Result run(const MaterialRegistry &m, const char *scene, double r, int ticks) {
	const std::size_t sand = m.find("Sand"), stone = m.find("Stone"),
					  water = m.find("Water"), vapour = m.find("Water vapour");
	Settings s;
	s.world.width = int(r * 8);
	s.world.height = int(r * 4);
	s.world.preset = 0;
	s.gravity.uniform = false;
	s.gravity.nbody = true;
	if (const char *threads = std::getenv("SCENES_THREADS")) s.time.threads = float(std::atoi(threads));
	World w(s.world, m);
	if (!std::strcmp(scene, "solids")) {
		disk(w, stone, r * 2.5, r * 2, r);
		disk(w, sand, r * 5.5, r * 2, r * 0.6);
		disk(w, water, r * 4, r * 0.8, r * 0.2);
	} else if (!std::strcmp(scene, "mixed")) {
		disk(w, stone, r * 2.5, r * 2, r * 0.8);
		disk(w, vapour, r * 5.5, r * 2, r * 0.9);
		disk(w, sand, r * 4, r * 0.8, r * 0.3);
	} else {
		disk(w, vapour, r * 2.5, r * 2, r);
		disk(w, vapour, r * 5.5, r * 2, r * 0.8);
	}
	const int warm = 10;
	Result	  result;
	for (int t = 0; t < ticks; ++t) {
		w.step(1.f / 60, s);
		if (t < warm) continue;
		const World::Timings &x = w.getTimings();
		result.ms.gravity += x.gravity;
		result.ms.bodies += x.bodies;
		result.ms.scan += x.scan;
		result.ms.heat += x.heat;
		result.ms.reactions += x.reactions;
		result.ms.settle += x.settle;
		result.ms.total += x.total;
		result.worst = std::max(result.worst, x.total);
	}
	const float k = 1.f / float(ticks - warm);
	for (float *v : {&result.ms.gravity, &result.ms.bodies, &result.ms.scan, &result.ms.heat,
					 &result.ms.reactions, &result.ms.settle, &result.ms.total})
		*v *= k;
	result.particles = w.getParticleCount();
	result.bodies = w.getBodies().size();
	result.awake = w.getAwakeChunkCount();
	return result;
}

} // namespace

int main(int argc, char **argv) {
	MaterialRegistry m;
	if (argc >= 4) {
		const Result r = run(m, argv[1], std::atof(argv[2]), std::atoi(argv[3]));
		std::printf("{\"scene\":\"%s\",\"particles\":%zu,\"bodies\":%zu,\"awake\":%zu,"
					"\"total\":%.2f,\"gravity\":%.2f,\"bodiesMs\":%.2f,\"scan\":%.2f,"
					"\"heat\":%.2f,\"reactions\":%.2f,\"settle\":%.2f,\"worst\":%.2f}\n",
					argv[1], r.particles, r.bodies, r.awake, r.ms.total, r.ms.gravity,
					r.ms.bodies, r.ms.scan, r.ms.heat, r.ms.reactions, r.ms.settle, r.worst);
		return 0;
	}
	std::printf("%-7s %10s %6s %6s | %7s %7s %7s %7s %7s | %7s | ms per tick\n", "scene",
				"particles", "bodies", "awake", "total", "gravity", "bodies", "scan", "heat",
				"worst");
	for (const char *scene : {"solids", "mixed", "gas"})
		for (const double r : {60.0, 120.0, 200.0, 300.0}) {
			const Result x = run(m, scene, r, 60);
			std::printf("%-7s %10zu %6zu %6zu | %7.2f %7.2f %7.2f %7.2f %7.2f | %7.2f\n",
						scene, x.particles, x.bodies, x.awake, x.ms.total, x.ms.gravity,
						x.ms.bodies, x.ms.scan, x.ms.heat, x.worst);
			std::fflush(stdout);
		}
	return 0;
}
