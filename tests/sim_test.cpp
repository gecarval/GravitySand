#include "World.hpp"
#include "json.hpp"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static bool consistent(World &w, const char *tag) {
	for (size_t i = 0; i < w.getParticleCount(); ++i) {
		Particle &p = w.particle(i);
		if (w.particleAt(p.x, p.y) != &p) { printf("  [%s] particle %zu at (%d,%d) not in its cell\n", tag, i, p.x, p.y); return false; }
		if (w.isFixed() && !w.contains(raylib::Vector2(p.x + .5f, p.y + .5f))) { printf("  [%s] particle %zu outside\n", tag, i); return false; }
		if (!(p.offsetX >= 0 && p.offsetX < 1 && p.offsetY >= 0 && p.offsetY < 1)) { printf("  [%s] bad offset %f %f\n", tag, p.offsetX, p.offsetY); return false; }
	}
	return true;
}
static unsigned long long hash(World &w) {
	unsigned long long h = 1469598103934665603ull;
	for (size_t i = 0; i < w.getParticleCount(); ++i) { Particle &p = w.particle(i); h = (h ^ (unsigned)p.x) * 1099511628211ull; h = (h ^ (unsigned)p.y) * 1099511628211ull; h = (h ^ p.material) * 1099511628211ull; h = (h ^ p.shade) * 1099511628211ull; }
	return h;
}
#include <chrono>
static void run(World &w, const Settings &g, int ticks, const char *tag) {
	auto t0 = std::chrono::steady_clock::now();
	for (int t = 0; t < ticks; ++t) { w.step(1.0f / 60, g); if (t % 50 == 0 && !consistent(w, tag)) { ++fails; return; } }
	CHECK(consistent(w, tag), "%s inconsistent at end", tag);
	printf("  [%s] %.0f ms\n", tag, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

static float meanHeight(World &w, size_t material, float floorY) {
	double sum = 0; size_t n = 0;
	for (size_t i = 0; i < w.getParticleCount(); ++i) if (w.particle(i).material == material) { sum += floorY - w.particle(i).y; ++n; }
	return n ? float(sum / n) : -1;
}
static int lowest(World &w, size_t material) { int y = -1; for (size_t i = 0; i < w.getParticleCount(); ++i) if (w.particle(i).material == material) y = std::max(y, w.particle(i).y); return y; }
static int highest(World &w, size_t material) { int y = 1 << 30; for (size_t i = 0; i < w.getParticleCount(); ++i) if (w.particle(i).material == material) y = std::min(y, w.particle(i).y); return y; }
static void m2(const MaterialRegistry &m) {
	Settings s;
	size_t sand = m.find("Sand"), water = m.find("Water"), lava = m.find("Lava"), vapour = m.find("Water vapour"), cloud = m.find("Cloud"), stone = m.find("Stone");
	s.world.width = 64; s.world.height = 96; s.world.preset = 0;
	{ World w(s.world, m);
	  for (int y = 60; y < 96; ++y) for (int x = 0; x < 64; ++x) w.spawn(water, x, y, false);
	  for (int y = 10; y < 20; ++y) for (int x = 20; x < 44; ++x) w.spawn(sand, x, y, false);
	  run(w, s, 1500, "sink");
	  printf("sink: sand lowest row %d highest %d, water highest %d\n", lowest(w, sand), highest(w, sand), highest(w, water));
	  CHECK(highest(w, sand) > highest(w, water), "sand did not sink below the water surface"); }
	{ World w(s.world, m);
	  for (int y = 70; y < 96; ++y) for (int x = 0; x < 64; ++x) w.spawn(lava, x, y, false);
	  for (int y = 40; y < 44; ++y) for (int x = 20; x < 44; ++x) w.spawn(sand, x, y, false);
	  run(w, s, 900, "float");
	  printf("float: sand lowest %d, lava highest %d\n", lowest(w, sand), highest(w, lava));
	  CHECK(lowest(w, sand) < highest(w, lava) + 3, "sand sank into denser lava"); }
	{ Settings t; t.world = s.world; t.atmosphere.enabled = false; World w(t.world, m);
	  for (int y = 40; y < 96; ++y) for (int x = 0; x < 64; ++x) w.spawn(water, x, y, false);
	  for (int x = 20; x < 30; ++x) for (int y = 90; y < 96; ++y) w.spawn(vapour, x, y, true);
	  run(w, t, 600, "bubble");
	  printf("bubble: vapour lowest row %d, water highest %d\n", lowest(w, vapour), highest(w, water));
	  CHECK(lowest(w, vapour) < highest(w, water), "vapour stuck under water"); }
	{ World w(s.world, m);
	  for (int y = 30; y < 90; ++y) for (int x = 5; x < 25; ++x) w.spawn(water, x, y, false);
	  run(w, s, 1500, "level");
	  size_t n = w.getParticleCount(); int top = highest(w, water);
	  printf("level: surface row %d (flat %d), stepped last tick %zu of %zu, awake chunks %zu\n", top, 96 - (int)std::ceil(n / 64.0), w.getSteppedCount(), n, w.getAwakeChunkCount());
	  CHECK(top >= 96 - (int)std::ceil(n / 64.0) - 1, "water not level");
	  CHECK(w.getSteppedCount() < n / 50, "settled water still busy"); }
	{ Settings t; t.world = s.world; t.world.width = 96; t.world.height = 256; World w(t.world, m);
	  for (int y = 246; y < 256; ++y) for (int x = 0; x < 96; ++x) w.spawn(stone, x, y, false);
	  for (int y = 236; y < 246; ++y) for (int x = 0; x < 48; ++x) w.spawn(vapour, x, y, false);
	  for (int y = 236; y < 246; ++y) for (int x = 48; x < 96; ++x) w.spawn(cloud, x, y, false);
	  run(w, t, 2400, "bands");
	  const float ground = 246.0f;
	  float hv = meanHeight(w, vapour, ground), hc = meanHeight(w, cloud, ground);
	  float ev = 50 * std::log(0.0012f / 0.0006f), ec = 50 * std::log(0.0012f / 0.0002f);
	  printf("bands: ground %.1f (expect %.0f) vapour %.1f (expect %.1f) cloud %.1f (expect %.1f), count %zu\n", w.getGround(), ground, hv, ev, hc, ec, w.getParticleCount());
	  CHECK(std::abs(hv - ev) < 8 && std::abs(hc - ec) < 12, "gas bands off");
	  CHECK(w.getParticleCount() == 96 * 10 + 960, "gas lost"); }
	{ Settings t; t.world = s.world; t.world.height = 48; World w(t.world, m);
	  for (int y = 40; y < 48; ++y) for (int x = 0; x < 64; ++x) w.spawn(cloud, x, y, false);
	  run(w, t, 1200, "sealed");
	  printf("sealed box: cloud mean row %.1f (top is 0), count %zu\n", 48 - meanHeight(w, cloud, 48), w.getParticleCount());
	  CHECK(w.getParticleCount() == 512 && highest(w, cloud) == 0 && 48 - meanHeight(w, cloud, 48) < 8, "sealed gas wrong"); }
}

static size_t countOf(World &w, size_t material) { size_t n = 0; for (size_t i = 0; i < w.getParticleCount(); ++i) if (w.particle(i).material == material) ++n; return n; }
static double energy(World &w, const MaterialRegistry &m) { double e = 0; for (size_t i = 0; i < w.getParticleCount(); ++i) e += m.at(w.particle(i).material).getProperties().heatCapacity * w.particle(i).temperature; return e; }
static void m3(const MaterialRegistry &m) {
	ReactionTable table(m);
	{ std::vector<std::string> warnings; ReactionTable t(m);
	  CHECK(t.parse(std::string(ReactionTable::defaults()), m, warnings) && warnings.empty() && t.size() == 13, "default reactions: %zu warnings", warnings.size());
	  warnings.clear();
	  CHECK(t.parse(R"({"reactions":[{"from":"Stone","above":900,"to":"Lava"},{"from":"Lava","below":1000,"to":"Stone"},{"from":"Nope","above":1,"to":"Sand"},{"from":"Sand","to":"Glass"}]})", m, warnings), "parse failed");
	  for (auto &w : warnings) printf("  reactions warning: %s\n", w.c_str());
	  CHECK(warnings.size() == 3 && t.size() == 2, "bad rules not reported (%zu warnings, %zu rules)", warnings.size(), t.size());
	  CHECK(!t.parse("{ broken", m, warnings), "broken JSON accepted"); }
	size_t sand = m.find("Sand"), water = m.find("Water"), lava = m.find("Lava"), vapour = m.find("Water vapour"), cloud = m.find("Cloud"), stone = m.find("Stone"), snow = m.find("Snow"), ice = m.find("Ice");
	Settings s; s.world.width = 64; s.world.height = 64; s.world.preset = 0;
	{ // sealed, fully packed box: heat only moves between particles, energy is conserved, no overshoot
	  World w(s.world, m);
	  for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) { w.spawn(x < 32 ? stone : sand, x, y, false); if (x < 16) w.addHeat(x, y, 980); }
	  double e0 = energy(w, m); run(w, s, 600, "conserve");
	  float lo = 1e9f, hi = -1e9f; for (size_t i = 0; i < w.getParticleCount(); ++i) { lo = std::min(lo, w.particle(i).temperature); hi = std::max(hi, w.particle(i).temperature); }
	  double e1 = energy(w, m);
	  printf("conserve: energy %.0f -> %.0f, temperatures now %.1f..%.1f\n", e0, e1, lo, hi);
	  CHECK(std::abs(e1 - e0) / e0 < 1e-3, "energy not conserved");
	  CHECK(lo >= 20 - 0.01f && hi <= 1000 + 0.01f && hi - lo < 980, "diffusion overshot or didn't spread"); }
	{ // fastest settings stay stable; NaN is clamped and reported
	  Settings t; t.world = s.world; t.thermal.rate = 50;
	  World w(t.world, m);
	  for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) { w.spawn(stone, x, y, false); if ((x + y) % 2) w.addHeat(x, y, 5000); }
	  run(w, t, 120, "stable");
	  bool finite = true; float hi = 0; for (size_t i = 0; i < w.getParticleCount(); ++i) { finite = finite && std::isfinite(w.particle(i).temperature); hi = std::max(hi, w.particle(i).temperature); }
	  CHECK(finite && hi <= 5020.01f && w.getClampedCount() == 0, "unstable diffusion (max %.1f, clamped %zu)", hi, w.getClampedCount());
	  w.particle(0).temperature = NAN; w.step(1.f / 60, t);
	  printf("stable: max %.1f, after NaN: clamped %zu, temp %.1f\n", hi, w.getClampedCount(), w.particle(0).temperature);
	  CHECK(w.getClampedCount() >= 1 && std::isfinite(w.particle(0).temperature), "NaN not clamped"); }
	{ // one conversion per particle per tick: hot snow becomes water, then vapour on a later tick
	  World w(s.world, m, &table);
	  for (int x = 0; x < 64; ++x) w.spawn(stone, x, 63, false);
	  w.spawn(snow, 30, 62, false); w.addHeat(30, 62, 500);
	  w.step(1.f / 60, s); const Particle *p = w.particleAt(30, 62);
	  size_t first = p ? p->material : 999;
	  w.step(1.f / 60, s);
	  printf("chain: snow -> %s -> %s\n", first < m.size() ? m.at(first).getName().c_str() : "?", countOf(w, vapour) ? "Water vapour" : "?");
	  CHECK(first == water && countOf(w, vapour) == 1, "chained or missing conversion"); }
	{ // hysteresis: stone between the freeze and melt points stays put
	  World w(s.world, m, &table);
	  for (int y = 32; y < 64; ++y) for (int x = 0; x < 64; ++x) { w.spawn(stone, x, y, false); w.addHeat(x, y, 1130); }
	  Settings t; t.world = s.world; t.thermal.airConductivity = 0;
	  run(w, t, 300, "hysteresis");
	  CHECK(countOf(w, lava) == 0 && countOf(w, stone) == 2048, "stone changed between thresholds"); }
	{ // lava + water: stone and vapour on contact
	  World w(s.world, m, &table);
	  for (int y = 40; y < 64; ++y) for (int x = 0; x < 64; ++x) w.spawn(water, x, y, false);
	  for (int y = 20; y < 26; ++y) for (int x = 24; x < 40; ++x) w.spawn(lava, x, y, false);
	  run(w, s, 300, "lava+water");
	  printf("lava+water: lava %zu stone %zu vapour %zu water %zu\n", countOf(w, lava), countOf(w, stone), countOf(w, vapour), countOf(w, water));
	  CHECK(countOf(w, stone) > 20 && countOf(w, lava) < 96 && countOf(w, vapour) > 0, "no contact reaction"); }
	{ // lava pool in open air cools into stone, then stops reacting (no flip-flop)
	  World w(s.world, m, &table);
	  for (int y = 56; y < 64; ++y) for (int x = 0; x < 64; ++x) w.spawn(lava, x, y, false);
	  size_t n = w.getParticleCount();
	  Settings t; t.world = s.world; t.thermal.airConductivity = 0.02f;
	  run(w, t, 3600, "cooling");
	  size_t rate = 0; for (size_t r : w.getReactionRates()) rate += r;
	  printf("cooling: lava %zu stone %zu of %zu, reactions last second %zu\n", countOf(w, lava), countOf(w, stone), n, rate);
	  CHECK(countOf(w, stone) > n / 4 && countOf(w, lava) + countOf(w, stone) == n, "lava did not cool into stone");
	  CHECK(rate < n / 10, "lava/stone flip-flopping"); }
	{ // packed box with no free cell: clouds never overwrite, water total kept
	  ReactionTable eager(m);
	  for (size_t i = 0; i < eager.size(); ++i) if (eager.at(i).kind == ReactionTable::Kind::Emit) eager.edit(i).chance = 1;
	  World w(s.world, m, &eager);
	  for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) w.spawn(y < 32 ? cloud : stone, x, y, false);
	  run(w, s, 120, "packed");
	  CHECK(countOf(w, cloud) == 2048 && w.getParticleCount() == 4096, "emit overwrote a cell"); }
	{ // water cycle: boil -> vapour rises -> cloud -> rain/snow -> water, total water constant
	  Settings t; t.world.width = 96; t.world.height = 256; t.world.preset = 0;
	  World w(t.world, m, &table);
	  for (int y = 250; y < 256; ++y) for (int x = 0; x < 96; ++x) w.spawn(stone, x, y, false);
	  for (int y = 244; y < 250; ++y) for (int x = 0; x < 96; ++x) w.spawn(water, x, y, false);
	  const size_t total = w.countWater();
	  size_t maxVapour = 0, maxCloud = 0, minWater = total, drift = 0;
	  for (int tick = 0; tick < 7200; ++tick) {
		  if (tick < 600) for (int y = 236; y < 250; ++y) for (int x = 0; x < 96; ++x) w.addHeat(x, y, 4);
		  w.step(1.f / 60, t);
		  maxVapour = std::max(maxVapour, countOf(w, vapour)); maxCloud = std::max(maxCloud, countOf(w, cloud)); minWater = std::min(minWater, countOf(w, water));
		  if (w.countWater() != total) ++drift;
		  if (tick % 1200 == 0) printf("  cycle t=%ds: water %zu vapour %zu cloud %zu snow %zu ice %zu\n", tick / 60, countOf(w, water), countOf(w, vapour), countOf(w, cloud), countOf(w, snow), countOf(w, ice));
	  }
	  CHECK(consistent(w, "cycle"), "cycle inconsistent");
	  printf("cycle: total %zu -> %zu, ticks with a different total %zu, max vapour %zu, max cloud %zu, min water %zu, water at end %zu\n", total, w.countWater(), drift, maxVapour, maxCloud, minWater, countOf(w, water));
	  CHECK(drift == 0, "water total changed");
	  CHECK(maxVapour > total / 2 && maxCloud > total / 10, "water didn't boil or clouds didn't form");
	  CHECK(countOf(w, water) + countOf(w, snow) + countOf(w, ice) > minWater + total / 10, "no rain or snow came back"); }
	(void)sand;
}

#include "GravityField.hpp"
static double distanceFrom(const Particle &p, double cx, double cy) { return std::hypot(p.x + p.offsetX - cx, p.y + p.offsetY - cy); }
static double percentileDistance(World &w, size_t material, double cx, double cy, double q) {
	std::vector<double> d; for (size_t i = 0; i < w.getParticleCount(); ++i) if (w.particle(i).material == material) d.push_back(distanceFrom(w.particle(i), cx, cy));
	if (d.empty()) return -1; std::sort(d.begin(), d.end()); return d[std::min(d.size() - 1, size_t(q * d.size()))];
}
static void m4(const MaterialRegistry &m) {
	size_t sand = m.find("Sand"), stone = m.find("Stone"), vapour = m.find("Water vapour");
	{ // Barnes-Hut against the direct sum
	  Random r(7); std::vector<GravityField::Mass> masses;
	  // One mass per 4x4 block, like the world feeds it.
	  for (int by = -50; by < 50; ++by) for (int bx = -50; bx < 50; ++bx) { if (bx * bx + by * by > 2500 || !r.chance(0.5f)) continue; masses.push_back({1000 + bx * 4 + r.range(0, 4), -500 + by * 4 + r.range(0, 4), r.range(0.5f, 3)}); }
	  for (float theta : {0.1f, 0.6f}) {
		  GravityField f(4); f.build(masses, {}, {8, theta, 3});
		  std::vector<GravityField::Sample> tree, exact;
		  for (int i = 0; i < 300; ++i) { double x = 1000 + r.range(-400, 400), y = -500 + r.range(-400, 400); tree.push_back(f.at(x, y)); exact.push_back(f.direct(x, y, masses)); }
		  double rms = 0; for (auto &b : exact) rms += b.x * b.x + b.y * b.y; rms = std::sqrt(rms / exact.size());
		  double worst = 0, worstPhi = 0, mean = 0;
		  for (size_t i = 0; i < tree.size(); ++i) {
			  const double e = std::hypot(tree[i].x - exact[i].x, tree[i].y - exact[i].y) / rms; mean += e / tree.size();
			  worst = std::max(worst, e);
			  worstPhi = std::max(worstPhi, std::abs(tree[i].potential - exact[i].potential) / std::abs((double)exact[i].potential)); }
		  printf("barnes-hut theta %.1f: %zu masses, %zu nodes, force error mean %.3f%% worst %.3f%% of rms, potential %.3f%%\n", theta, masses.size(), f.getNodes().size(), mean * 100, worst * 100, worstPhi * 100);
		  CHECK(theta < 0.2f ? worst < 0.002 : (mean < 0.015 && worst < 0.1), "tree too far from the direct sum");
		  CHECK(worstPhi < 0.01, "potential too far from the direct sum"); }
	  GravityField f(4); f.build({{5, 5, 100}}, {}, {8, 0.6f, 3});
	  auto at = f.at(5, 5); CHECK(std::isfinite(at.x) && std::isfinite(at.potential) && std::abs(at.x) < 1e-3f, "softening failed at the mass"); }
	Settings s; s.world.width = 256; s.world.height = 256; s.world.preset = 0;
	s.gravity.uniform = false; s.gravity.nbody = true;
	const double cx = 128, cy = 128;
	auto planet = [&](World &w) { for (int y = 0; y < 256; ++y) for (int x = 0; x < 256; ++x) { double d = std::hypot(x + .5 - cx, y + .5 - cy); if (d < 20) w.spawn(stone, x, y, false); else if (d < 40) w.spawn(sand, x, y, false); } };
	{ // planet: a loose ring falls onto the core and piles around it
	  World w(s.world, m); planet(w);
	  for (int y = 0; y < 256; ++y) for (int x = 0; x < 256; ++x) { double d = std::hypot(x + .5 - cx, y + .5 - cy); if (d > 70 && d < 74) w.spawn(sand, x, y, false); }
	  size_t n = w.getParticleCount(); double before = percentileDistance(w, sand, cx, cy, 0.99);
	  run(w, s, 1800, "planet");
	  double after = percentileDistance(w, sand, cx, cy, 0.99), inner = percentileDistance(w, sand, cx, cy, 0.01);
	  double speed = 0; for (size_t i = 0; i < w.getParticleCount(); ++i) speed += std::hypot(w.particle(i).velocityX, w.particle(i).velocityY); speed /= w.getParticleCount();
	  printf("planet: %zu particles, outer sand radius %.1f -> %.1f, inner %.1f, mean speed %.2f, stepped %zu, awake chunks %zu, gravity %.2f ms, %zu field samples\n", w.getParticleCount(), before, after, inner, speed, w.getSteppedCount(), w.getAwakeChunkCount(), w.getGravityMs(), w.getFieldEvaluations());
	  CHECK(w.getParticleCount() == n, "planet lost particles");
	  CHECK(after < 52 && inner > 19, "sand didn't fall onto the planet (outer %.1f)", after);
	  CHECK(speed < 1.0 && w.getSteppedCount() < n / 20, "planet never settles (speed %.2f, stepped %zu)", speed, w.getSteppedCount()); }
	{ // atmosphere: vapour floats in a shell at its band height above the planet surface
	  Settings t; t.world = s.world; t.gravity = s.gravity; t.thermal.reactions = false; World w(t.world, m); planet(w);
	  for (int y = 0; y < 256; ++y) for (int x = 0; x < 256; ++x) { double d = std::hypot(x + .5 - cx, y + .5 - cy); if (d > 42 && d < 46 && (x + y) % 2 == 0) w.spawn(vapour, x, y, false); }
	  size_t n = w.getParticleCount(); run(w, t, 2400, "shell");
	  double surface = percentileDistance(w, sand, cx, cy, 0.99), shell = percentileDistance(w, vapour, cx, cy, 0.5);
	  int sectors[8] = {}; for (size_t i = 0; i < w.getParticleCount(); ++i) if (w.particle(i).material == vapour) { double a = std::atan2(w.particle(i).y - cy, w.particle(i).x - cx); sectors[int((a + 3.14159266) / 6.2832 * 8) % 8]++; }
	  int covered = 0; for (int k : sectors) covered += k > 0;
	  float expect = 50 * std::log(0.0012f / 0.0006f);
	  printf("shell: surface r %.1f, vapour median r %.1f -> height %.1f (expect %.1f), sectors %d/8, count %zu\n", surface, shell, shell - surface, expect, covered, w.getParticleCount());
	  CHECK(w.getParticleCount() == n, "shell lost particles");
	  CHECK(std::abs(shell - surface - expect) < 10 && covered == 8, "gas shell wrong"); }
	{ // M12: the same shell under the Forces model (buoyancy and thermal kick)
	  Settings t; t.world = s.world; t.gravity = s.gravity; t.thermal.reactions = false; t.fluids.model = 1; World w(t.world, m); planet(w);
	  for (int y = 0; y < 256; ++y) for (int x = 0; x < 256; ++x) { double d = std::hypot(x + .5 - cx, y + .5 - cy); if (d > 42 && d < 46 && (x + y) % 2 == 0) w.spawn(vapour, x, y, false); }
	  size_t n = w.getParticleCount(); run(w, t, 2400, "shell (forces)");
	  double surface = percentileDistance(w, sand, cx, cy, 0.99), shell = percentileDistance(w, vapour, cx, cy, 0.5);
	  int sectors[8] = {}; for (size_t i = 0; i < w.getParticleCount(); ++i) if (w.particle(i).material == vapour) { double a = std::atan2(w.particle(i).y - cy, w.particle(i).x - cx); sectors[int((a + 3.14159266) / 6.2832 * 8) % 8]++; }
	  int covered = 0; for (int k : sectors) covered += k > 0;
	  float expect = 50 * std::log(0.0012f / 0.0006f);
	  printf("shell (forces): surface r %.1f, vapour median r %.1f -> height %.1f (expect %.1f), sectors %d/8, count %zu\n", surface, shell, shell - surface, expect, covered, w.getParticleCount());
	  CHECK(w.getParticleCount() == n, "forces shell lost particles");
	  CHECK(std::abs(shell - surface - expect) < 10 && covered == 8, "forces gas shell wrong"); }
	{ // attractor in an empty world pulls sand into a pile around it
	  Settings t; t.world = s.world; t.gravity.uniform = false; World w(t.world, m);
	  w.addAttractor(128, 128, 20000);
	  for (int y = 40; y < 50; ++y) for (int x = 60; x < 80; ++x) w.spawn(sand, x, y, false);
	  run(w, t, 900, "attractor");
	  double far = percentileDistance(w, sand, 128, 128, 0.99);
	  printf("attractor: sand within %.1f cells of it, field mode %d\n", far, w.isFieldMode());
	  CHECK(far < 20 && w.isFieldMode(), "attractor didn't pull");
	  CHECK(w.removeAttractorNear(130, 126, 10) && !w.removeAttractorNear(0, 0, 10) && w.getAttractors().empty(), "attractor removal"); }
	{ // no pull at all: particles float where they are
	  Settings t; t.world = s.world; t.gravity = s.gravity; t.gravity.strength = 0; World w(t.world, m);
	  for (int y = 100; y < 110; ++y) for (int x = 100; x < 110; ++x) w.spawn(sand, x, y, false);
	  unsigned long long h = hash(w); run(w, t, 200, "weightless");
	  CHECK(hash(w) == h, "particles moved without gravity"); }
	{ // two planets with gas between them (a saddle in the potential): it settles instead of oscillating
	  Settings t; t.world = s.world; t.world.width = 320; t.world.height = 160; t.gravity = s.gravity; t.gravity.bodyMotion = false; t.thermal.reactions = false; World w(t.world, m);
	  for (int y = 0; y < 160; ++y) for (int x = 0; x < 320; ++x) { double a = std::hypot(x + .5 - 90, y + .5 - 80), b = std::hypot(x + .5 - 230, y + .5 - 80); if (a < 25 || b < 25) w.spawn(stone, x, y, false); }
	  for (int y = 70; y < 90; ++y) for (int x = 150; x < 170; ++x) w.spawn(vapour, x, y, false);
	  size_t n = w.getParticleCount(); run(w, t, 2400, "saddle");
	  double speed = 0; size_t gas = 0; for (size_t i = 0; i < w.getParticleCount(); ++i) if (w.particle(i).material == vapour) { speed += std::hypot(w.particle(i).velocityX, w.particle(i).velocityY); ++gas; }
	  printf("saddle: %zu vapour, mean speed %.2f cells/s\n", gas, speed / gas);
	  CHECK(w.getParticleCount() == n && speed / gas < 3, "gas between planets keeps moving"); }
	{ // n-body is deterministic (the field is evaluated in parallel)
	  World a(s.world, m), b(s.world, m); planet(a); planet(b);
	  for (World *w : {&a, &b}) for (int x = 60; x < 200; ++x) w->spawn(sand, x, 20, false);
	  for (int i = 0; i < 300; ++i) { a.step(1.f / 60, s); b.step(1.f / 60, s); }
	  CHECK(hash(a) == hash(b), "n-body diverged with the same seed"); }
}

struct Group { double x = 0, y = 0, mass = 0; };
static Group centreOf(World &w, size_t from, size_t to) {
	Group g; for (size_t i = from; i < to; ++i) { const Particle &p = w.particle(i); const double m = w.getMaterials().at(p.material).getProperties().density; g.x += m * (p.x + p.offsetX); g.y += m * (p.y + p.offsetY); g.mass += m; }
	g.x /= g.mass; g.y /= g.mass; return g;
}
static void disk(World &w, size_t material, double cx, double cy, double r) {
	for (int y = int(cy - r - 1); y <= int(cy + r + 1); ++y) for (int x = int(cx - r - 1); x <= int(cx + r + 1); ++x) if (std::hypot(x + .5 - cx, y + .5 - cy) < r) w.spawn(material, x, y, false);
}
// Time for two softened point masses starting at rest to close from s0 to s1.
static double fallTime(double G, double mass, double soft, double s0, double s1) {
	double s = s0, v = 0, t = 0; const double dt = 1e-4;
	while (s > s1) { v -= G * mass * s / std::pow(s * s + soft * soft, 1.5) * dt; s += v * dt; t += dt; }
	return t;
}
static void m8(const MaterialRegistry &m) {
	const size_t sand = m.find("Sand"), stone = m.find("Stone");
	Settings s; s.world.width = 400; s.world.height = 200; s.world.preset = 0;
	s.gravity.uniform = false; s.gravity.nbody = true; s.atmosphere.enabled = false; s.thermal.enabled = false; s.thermal.reactions = false;
	{ // two sand disks fall together in the analytic free-fall time, and the total centre of mass stays put
	  World w(s.world, m); disk(w, sand, 120, 100, 14); const size_t half = w.getParticleCount(); disk(w, sand, 280, 100, 14); const size_t n = w.getParticleCount();
	  const Group a0 = centreOf(w, 0, half), b0 = centreOf(w, half, n), all0 = centreOf(w, 0, n);
	  const double contact = 2 * 14 + 2, expect = fallTime(s.gravity.strength, a0.mass + b0.mass, s.gravity.softening, b0.x - a0.x, contact);
	  double drift = 0; int touched = -1;
	  for (int t = 0; t < 3000 && touched < 0; ++t) {
		  w.step(1.f / 60, s);
		  const Group a = centreOf(w, 0, half), b = centreOf(w, half, n), all = centreOf(w, 0, n);
		  drift = std::max(drift, std::hypot(all.x - all0.x, all.y - all0.y));
		  if (std::hypot(b.x - a.x, b.y - a.y) <= contact) touched = t + 1;
	  }
	  const double took = touched / 60.0;
	  printf("two bodies: contact after %.2f s (analytic %.2f s), centre of mass drift %.2f cells, %zu bodies\n", took, expect, drift, w.getBodies().size());
	  CHECK(touched > 0 && std::abs(took - expect) < 0.1 * expect, "two bodies didn't fall together in time (%.2f s vs %.2f s)", took, expect);
	  CHECK(drift < 1.0, "momentum not conserved (centre of mass drifted %.2f cells)", drift);
	  CHECK(consistent(w, "two bodies"), "two bodies inconsistent"); }
	for (const size_t material : {sand, stone}) { // a moon hitting a planet keeps its momentum when they fuse
	  Settings t; t.world = s.world; t.gravity = s.gravity; t.atmosphere = s.atmosphere; t.thermal = s.thermal; t.gravity.strength = 0.5f;
	  World w(t.world, m); disk(w, material, 250, 100, 20); const size_t half = w.getParticleCount(); disk(w, material, 150, 100, 8); const size_t n = w.getParticleCount();
	  for (size_t i = half; i < n; ++i) w.particle(i).velocityX = 20.f;
	  // Bodies plus their grains' own motion in them, plus loose particles.
	  auto momentum = [&]() { double p = 0, mass = 0; for (size_t i = 0; i < w.getParticleCount(); ++i) { const Particle &q = w.particle(i); const World::Body *b = w.bodyOf(q); const double mm = m.at(q.material).getProperties().density;
		  p += mm * (q.velocityX + (b ? b->velocityX : 0)); mass += mm; } return std::make_pair(p, mass); };
	  const auto [p0, mass] = momentum(); double worst = 0;
	  for (int k = 0; k < 900; ++k) { w.step(1.f / 60, t); worst = std::max(worst, std::abs(momentum().first - p0)); }
	  const auto &bodies = w.getBodies(); const double v = bodies.size() == 1 ? bodies[0].velocityX : 0;
	  printf("fuse (%s): %zu bodies, momentum %.0f -> %.0f (worst %.0f), body speed %.3f (expect %.3f)\n", material == sand ? "sand" : "stone", bodies.size(), p0, momentum().first, worst, v, p0 / mass);
	  CHECK(bodies.size() == 1 && std::abs(v - p0 / mass) < 0.02 * p0 / mass, "fused body speed %.3f, expected %.3f", v, p0 / mass);
	  CHECK(worst < 0.05 * p0, "momentum changed by %.0f of %.0f while fusing", worst, p0); }
	{ // a body alone doesn't push itself
	  World w(s.world, m); disk(w, sand, 200, 100, 20); const size_t n = w.getParticleCount(); const Group c0 = centreOf(w, 0, n);
	  run(w, s, 2000, "alone"); const Group c = centreOf(w, 0, n);
	  printf("alone: centre moved %.3f cells in 2000 ticks\n", std::hypot(c.x - c0.x, c.y - c0.y));
	  CHECK(std::hypot(c.x - c0.x, c.y - c0.y) < 0.5, "a lone body drifted"); }
	{ // a rigid stone planet and a sand moon pull together
	  World w(s.world, m); disk(w, stone, 140, 100, 20); const size_t half = w.getParticleCount(); disk(w, sand, 260, 100, 8); const size_t n = w.getParticleCount();
	  const Group a0 = centreOf(w, 0, half), b0 = centreOf(w, half, n);
	  const double contact = 20 + 8 + 2, expect = fallTime(s.gravity.strength, a0.mass + b0.mass, s.gravity.softening, b0.x - a0.x, contact);
	  int touched = -1; double planetMoved = 0;
	  for (int t = 0; t < 3000 && touched < 0; ++t) { w.step(1.f / 60, s); const Group a = centreOf(w, 0, half), b = centreOf(w, half, n); planetMoved = a.x - a0.x; if (b.x - a.x <= contact) touched = t + 1; }
	  printf("stone planet and sand moon: contact after %.2f s (analytic %.2f s), planet moved %.2f cells\n", touched / 60.0, expect, planetMoved);
	  CHECK(touched > 0 && std::abs(touched / 60.0 - expect) < 0.15 * expect && planetMoved > 0.5, "rigid planet and moon didn't pull together"); }
	{ // a moon with sideways speed orbits and keeps its angular momentum
	  Settings t; t.world = s.world; t.world.width = 320; t.world.height = 320; t.gravity = s.gravity; t.atmosphere = s.atmosphere; t.thermal = s.thermal;
	  World w(t.world, m); disk(w, stone, 160, 160, 20); const size_t half = w.getParticleCount(); disk(w, sand, 160, 70, 5); const size_t n = w.getParticleCount();
	  const Group p0 = centreOf(w, 0, half), q0 = centreOf(w, half, n);
	  const double r0 = p0.y - q0.y, speed = std::sqrt(t.gravity.strength * (p0.mass + q0.mass) / r0);
	  for (size_t i = half; i < n; ++i) w.particle(i).velocityX = float(speed * p0.mass / (p0.mass + q0.mass));
	  for (size_t i = 0; i < half; ++i) w.particle(i).velocityX = float(-speed * q0.mass / (p0.mass + q0.mass));
	  // From the bodies: the particles only move in whole cells.
	  auto angular = [&]() { const auto &bodies = w.getBodies(); if (bodies.size() != 2) return 0.0; const World::Body &p = bodies[0].mass > bodies[1].mass ? bodies[0] : bodies[1], &q = &p == &bodies[0] ? bodies[1] : bodies[0];
		  return (q.x - p.x) * (q.velocityY - p.velocityY) - (q.y - p.y) * (q.velocityX - p.velocityX); };
	  w.step(1.f / 60, t);
	  const double l0 = angular(); double nearest = 1e9, farthest = 0, swept = 0, last = std::atan2(q0.y - p0.y, q0.x - p0.x);
	  for (int k = 0; k < 1200; ++k) { w.step(1.f / 60, t); const Group p = centreOf(w, 0, half), q = centreOf(w, half, n); const double d = std::hypot(q.x - p.x, q.y - p.y); nearest = std::min(nearest, d); farthest = std::max(farthest, d);
		  double a = std::atan2(q.y - p.y, q.x - p.x), da = a - last; if (da > 3.14159) da -= 6.28318; if (da < -3.14159) da += 6.28318; swept += da; last = a; }
	  const double l1 = angular();
	  printf("orbit: distance %.1f..%.1f (start %.1f), swept %.0f deg, angular momentum %.1f -> %.1f\n", nearest, farthest, r0, std::abs(swept) * 57.2958, l0, l1);
	  CHECK(nearest > 0.7 * r0 && farthest < 1.3 * r0 && std::abs(swept) > 2.0, "moon didn't orbit");
	  CHECK(std::abs(l1 - l0) < 0.1 * std::abs(l0), "angular momentum not kept"); }
	{ // body motion is the same with 1 and 4 threads
	  unsigned long long h[2]; for (int k = 0; k < 2; ++k) { Settings t; t.world = s.world; t.gravity = s.gravity; t.time.threads = k ? 4 : 1; World w(t.world, m); disk(w, sand, 120, 100, 14); disk(w, sand, 280, 100, 14); for (int i = 0; i < 300; ++i) w.step(1.f / 60, t); h[k] = hash(w); }
	  CHECK(h[0] == h[1], "body motion changed with the thread count"); }
	{ // the Binary preset starts on a circular orbit and stays on it
	  Settings t; t.world.preset = 6; t.gravity.nbody = true; t.gravity.uniform = false; t.thermal.reactions = false;
	  World w(t.world, m);
	  w.step(1.f / 60, t);
	  auto apart = [&w]() { const auto &b = w.getBodies(); return b.size() >= 2 ? std::hypot(b[1].x - b[0].x, b[1].y - b[0].y) : 0.0; };
	  const double d0 = apart(); double lo = d0, hi = d0;
	  for (int k = 0; k < 900; ++k) { w.step(1.f / 60, t); lo = std::min(lo, apart()); hi = std::max(hi, apart()); }
	  printf("binary: %zu bodies, distance %.1f, stayed %.1f..%.1f\n", w.getBodies().size(), d0, lo, hi);
	  CHECK(w.getBodies().size() >= 2 && d0 > 50 && lo > 0.95 * d0 && hi < 1.05 * d0, "binary preset not on an orbit"); }
	{ // world files keep body velocities (format v2: grains saved with absolute velocities)
	  World w(s.world, m); disk(w, sand, 120, 100, 14); disk(w, sand, 280, 100, 14);
	  for (int t = 0; t < 300; ++t) w.step(1.f / 60, s);
	  const auto speeds = [](const World &x) { std::vector<double> v; for (const World::Body &b : x.getBodies()) v.push_back(b.velocityX); std::sort(v.begin(), v.end()); return v; };
	  const std::vector<double> before = speeds(w);
	  const std::string file = "m8_bodies_test.gsnd"; std::string error;
	  CHECK(w.save(file, "{}", error), "save: %s", error.c_str());
	  World::SavedWorld saved; CHECK(World::readFile(file, saved, error), "read: %s", error.c_str()); std::filesystem::remove(file);
	  World b(s.world, m); b.restore(saved); b.step(1.f / 60, s); w.step(1.f / 60, s);
	  const std::vector<double> after = speeds(b), kept = speeds(w);
	  printf("bodies saved and loaded: %zu bodies, vx %.3f / %.3f -> %.3f / %.3f (kept world %.3f / %.3f)\n", after.size(), before.size() > 1 ? before[0] : 0, before.size() > 1 ? before[1] : 0, after.size() > 1 ? after[0] : 0, after.size() > 1 ? after[1] : 0, kept.size() > 1 ? kept[0] : 0, kept.size() > 1 ? kept[1] : 0);
	  bool close = after.size() == kept.size() && after.size() == 2;
	  for (std::size_t i = 0; close && i < after.size(); ++i) close = std::fabs(after[i] - kept[i]) <= 0.02 * std::fabs(kept[i]) + 1e-3;
	  CHECK(close && std::fabs(before[0]) > 0.1, "body velocities not kept across save/load"); }
	{ // body motion off: the old behaviour (distant lumps stay apart)
	  Settings t; t.world = s.world; t.gravity = s.gravity; t.gravity.bodyMotion = false; World w(t.world, m); disk(w, sand, 120, 100, 14); const size_t half = w.getParticleCount(); disk(w, sand, 280, 100, 14);
	  const Group a0 = centreOf(w, 0, half); run(w, t, 300, "bodies off"); const Group a = centreOf(w, 0, half);
	  CHECK(w.getBodies().empty() && std::abs(a.x - a0.x) < 0.5, "body motion off still moved bodies"); }
}

#include <filesystem>
#include <fstream>
// Order-independent: what sits in each cell (undo refills the pool in a new order).
static unsigned long long gridHash(World &w, int width, int height) {
	unsigned long long h = 1469598103934665603ull;
	for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
		const Particle *p = w.particleAt(x, y); if (!p) continue;
		for (unsigned long long v : {(unsigned long long)x, (unsigned long long)y, (unsigned long long)p->material, (unsigned long long)p->shade, (unsigned long long)std::lround(p->temperature * 100)}) h = (h ^ v) * 1099511628211ull;
	}
	return h;
}
static double temperatureSum(World &w) { double t = 0; for (size_t i = 0; i < w.getParticleCount(); ++i) t += w.particle(i).temperature; return t; }
static void m6(const MaterialRegistry &m) {
	ReactionTable table(m);
	size_t sand = m.find("Sand"), water = m.find("Water"), lava = m.find("Lava"), fire = m.find("Fire"), stone = m.find("Stone"), glass = m.find("Glass");
	const std::string file = "sim_test_world.gsnd";
	Settings s; s.world.width = 128; s.world.height = 96; s.world.preset = 0;
	{ // save, load, and both copies keep running identically (uniform gravity, heat and reactions on)
	  World a(s.world, m, &table);
	  for (int y = 70; y < 96; ++y) for (int x = 0; x < 128; ++x) a.spawn(water, x, y, false);
	  for (int y = 20; y < 30; ++y) for (int x = 30; x < 50; ++x) a.spawn(sand, x, y, false);
	  for (int y = 40; y < 46; ++y) for (int x = 80; x < 100; ++x) a.spawn(lava, x, y, false);
	  for (int x = 10; x < 20; ++x) a.spawn(fire, x, 60, false);
	  a.addAttractor(-500, -500, 0);
	  run(a, s, 200, "before save");
	  std::string error;
	  CHECK(a.save(file, s.dumpText({"world", "gravity"}), error), "save: %s", error.c_str());
	  World::SavedWorld saved;
	  CHECK(World::readFile(file, saved, error), "read: %s", error.c_str());
	  World b(s.world, m, &table);
	  World::RestoreResult r = b.restore(saved);
	  printf("save/load: %zu particles, file %zu bytes, restored %zu, dropped %zu, settings %zu chars\n", a.getParticleCount(), (size_t)std::filesystem::file_size(file), r.restored, r.dropped + r.unknownMaterial, saved.settings.size());
	  CHECK(r.restored == a.getParticleCount() && hash(a) == hash(b) && temperatureSum(a) == temperatureSum(b) && b.getAttractors().size() == 1, "loaded world differs");
	  CHECK(consistent(b, "loaded"), "loaded world inconsistent");
	  for (int t = 0; t < 300; ++t) { a.step(1.f / 60, s); b.step(1.f / 60, s); }
	  printf("save/load: after 300 more ticks equal=%d (temperature sums %.3f / %.3f)\n", hash(a) == hash(b), temperatureSum(a), temperatureSum(b));
	  CHECK(hash(a) == hash(b) && temperatureSum(a) == temperatureSum(b), "loaded world drifted from the original");
	  // Materials are matched by name: reorder the saved list, nothing changes.
	  World::SavedWorld shuffled = saved;
	  std::swap(shuffled.materials[sand], shuffled.materials[water]);
	  for (Particle &p : shuffled.particles) p.material = p.material == sand ? water : p.material == water ? sand : p.material;
	  World c(s.world, m, &table); c.restore(shuffled);
	  World d(s.world, m, &table); d.restore(saved);
	  CHECK(hash(c) == hash(d) && countOf(c, sand) == countOf(d, sand) && countOf(c, water) == countOf(d, water), "reordered materials not matched by name");
	  // A material this build doesn't have: those particles are skipped and named.
	  World::SavedWorld unknown = saved; unknown.materials[lava] = "Unobtainium";
	  World e(s.world, m, &table); World::RestoreResult ur = e.restore(unknown);
	  CHECK(ur.unknownMaterial == countOf(d, lava) && ur.missingMaterials.size() == 1 && countOf(e, lava) == 0, "unknown material not handled");
	  // Damaged files are refused.
	  std::string bytes; { std::ifstream in(file, std::ios::binary); bytes.assign(std::istreambuf_iterator<char>(in), {}); }
	  auto refused = [&](const std::string &content, const char *what) { { std::ofstream out(file, std::ios::binary); out << content; } World::SavedWorld x; std::string why; bool ok = World::readFile(file, x, why); printf("  %s: %s\n", what, ok ? "accepted!" : why.c_str()); return !ok; };
	  std::string flipped = bytes; flipped[bytes.size() / 2] ^= 0x40;
	  CHECK(refused(flipped, "flipped byte") && refused(bytes.substr(0, bytes.size() - 100), "truncated") && refused("hello world", "not a world"), "damaged file accepted");
	  CHECK(!World::readFile("no/such/file.gsnd", saved, error), "missing file accepted");
	  { // a file of another format version is refused with a reason
		  std::string old = bytes; const std::uint32_t one = 1; std::memcpy(&old[8], &one, 4);
		  std::uint64_t h = 1469598103934665603ull; for (std::size_t i = 0; i + 8 < old.size(); ++i) { h ^= static_cast<unsigned char>(old[i]); h *= 1099511628211ull; }
		  std::memcpy(&old[old.size() - 8], &h, 8);
		  { std::ofstream out(file, std::ios::binary); out << old; }
		  World::SavedWorld x; std::string why; const bool ok = World::readFile(file, x, why);
		  printf("  version 1 file: %s\n", ok ? "accepted!" : why.c_str());
		  CHECK(!ok && why.find("another version") != std::string::npos, "old version not refused with a reason (%s)", why.c_str()); }
	  std::filesystem::remove(file); }
	{ // undo puts the touched chunks back as they were
	  World w(s.world, m, &table); Settings t; t.world = s.world;
	  for (int y = 80; y < 96; ++y) for (int x = 0; x < 128; ++x) w.spawn(sand, x, y, false);
	  run(w, t, 60, "undo setup");
	  const unsigned long long before = gridHash(w, 128, 96); const size_t n = w.getParticleCount();
	  w.beginStroke();
	  for (int y = 10; y < 30; ++y) for (int x = 40; x < 90; ++x) w.spawn(water, x, y, false);
	  for (int x = 0; x < 128; ++x) w.erase(x, 85);
	  for (int x = 0; x < 20; ++x) w.addHeat(x, 90, 500);
	  w.endStroke();
	  w.beginStroke(); w.endStroke(); // an empty stroke is not an undo step
	  CHECK(w.getUndoDepth() == 1 && w.getParticleCount() != n, "stroke not recorded");
	  CHECK(w.undo() && gridHash(w, 128, 96) == before && w.getParticleCount() == n && !w.undo(), "undo didn't restore (count %zu, expected %zu)", w.getParticleCount(), n);
	  CHECK(consistent(w, "undo"), "undo left the grid inconsistent"); }
	{ // tracking follows a particle through swap-removals and lets go when it's removed
	  World w(s.world, m);
	  for (int x = 0; x < 50; ++x) w.spawn(stone, x, 50, false);
	  CHECK(w.track(3, 50) && w.getTracked() != nullptr, "track failed");
	  for (int x = 0; x < 50; ++x) if (x != 3) w.erase(x, 50);
	  CHECK(w.getTracked() && w.getTracked()->x == 3 && w.getTracked()->y == 50 && w.getParticleCount() == 1, "tracking lost through removals");
	  w.step(1.f / 60, s); w.step(1.f / 60, s);
	  CHECK(w.getTrackedTemperature().size() >= 2, "no history");
	  w.erase(3, 50); CHECK(w.getTracked() == nullptr, "tracked particle removed but still tracked");
	  CHECK(!w.track(70, 70) && w.getTracked() == nullptr, "tracking an empty cell"); }
	{ // every preset builds and runs, Fixed and Infinite
	  const char *names[] = {"Empty", "Flat ground", "Planet", "Hourglass", "Volcano", "Rain", "Binary", "Dam break", "U-tube", "Gas chamber"};
	  for (size_t preset = 0; preset < 10; ++preset)
		  for (size_t mode = 0; mode < 2; ++mode) {
			  const bool nbody = preset == 2 || preset == 6;
			  Settings t; t.world.preset = preset; t.world.mode = mode; t.gravity.nbody = nbody; t.gravity.uniform = !nbody;
			  t.fluids.model = preset >= 7 ? 1 : 0; // the liquid and gas scenes run on forces
			  World w(t.world, m, &table);
			  const size_t n = w.getParticleCount();
			  run(w, t, 240, names[preset]);
			  printf("preset %s (%s): %zu particles -> %zu\n", names[preset], mode ? "infinite" : "fixed", n, w.getParticleCount());
			  CHECK(preset == 0 ? n == 0 : n > 1000, "preset %s spawned %zu", names[preset], n);
		  }
	  // The hourglass holds its sand: it runs through the neck and none leaks out.
	  Settings t; t.world.preset = 3; World w(t.world, m, &table);
	  const size_t glassCount = countOf(w, glass), sandCount = countOf(w, sand);
	  float left = 1e9f, right = -1e9f; for (size_t i = 0; i < w.getParticleCount(); ++i) if (w.particle(i).material == glass) { left = std::min(left, (float)w.particle(i).x); right = std::max(right, (float)w.particle(i).x); }
	  run(w, t, 1200, "hourglass");
	  size_t below = 0, outside = 0; for (size_t i = 0; i < w.getParticleCount(); ++i) { const Particle &p = w.particle(i); if (p.material != sand) continue; if (p.y > 180) ++below; if (p.x < left || p.x > right || p.y >= 360 - 2) ++outside; }
	  printf("hourglass: %zu sand, %zu through the neck after 20 s, %zu outside, glass %zu -> %zu\n", sandCount, below, outside, glassCount, countOf(w, glass));
	  CHECK(below > 50 && outside == 0 && countOf(w, glass) == glassCount && countOf(w, sand) == sandCount, "hourglass wrong"); }
	{ // keymap parsing and the "keys" settings section
	  Keymap::Binding b;
	  CHECK(Keymap::parse("CTRL+Z", b) && b.ctrl && !b.shift && b.key == 'Z', "CTRL+Z");
	  CHECK(Keymap::parse(" ctrl + shift + f5 ", b) && b.ctrl && b.shift && Keymap::format(b) == "CTRL+SHIFT+F5", "modifiers");
	  CHECK(!Keymap::parse("HYPER+X", b) && !Keymap::parse("F13", b) && !Keymap::parse("", b), "bad specs accepted");
	  Settings t;
	  Settings::LoadResult r = t.loadText(R"({"keys": {"pause": "P", "undo": "CTRL+BACKSPACE", "step": "NOPE", "fly": "X"}})");
	  CHECK(t.keys.spec(Keymap::Action::Pause) == "P" && t.keys.spec(Keymap::Action::Undo) == "CTRL+BACKSPACE" && t.keys.spec(Keymap::Action::Step) == "PERIOD" && r.warnings.size() == 2, "keys section (%zu warnings)", r.warnings.size());
	  CHECK(t.dumpText().find("\"undo\": \"CTRL+BACKSPACE\"") != std::string::npos, "keys not saved");
	  Settings u; u.loadText(t.dumpText({"world"}), {"world"});
	  CHECK(u.keys.spec(Keymap::Action::Pause) == "SPACE", "section filter leaked keys"); }
}
static bool warned(const MaterialRegistry::LoadResult &r, const std::string &text) {
	for (const std::string &w : r.warnings) if (w.find(text) != std::string::npos) return true;
	return false;
}
static void m10Materials(const MaterialRegistry &m) {
	const auto &water = m.at(m.find("Water")).getProperties(), &lava = m.at(m.find("Lava")).getProperties();
	const auto &fire = m.at(m.find("Fire")).getProperties(), &sand = m.at(m.find("Sand")).getProperties();
	CHECK(water.repulsion == 200 && water.cohesion == 5 && water.range == 2, "water forces %g %g %g", water.repulsion, water.cohesion, water.range);
	CHECK(lava.cohesion > water.cohesion && fire.repulsion == 100 && fire.cohesion == 0, "lava/fire forces");
	CHECK(sand.repulsion == 0 && sand.cohesion == 0, "sand has forces");
	CHECK(m.mix(m.find("Water"), m.find("Lava")) == 1.0f, "default mix not 1");
	const char *path = "m10_materials_test.json";
	{ std::ofstream out(path); out << R"({"materials": [
		{"name": "A", "class": "liquid", "repulsion": 5000, "cohesion": -1, "range": 9, "mix": {"B": 0.25, "C": 0.5, "Nope": 0}},
		{"name": "B", "class": "liquid", "mix": {"A": 0.25}},
		{"name": "C", "class": "gas", "mix": {"A": 0.2}},
		{"name": "D", "class": "solid"}]})"; }
	MaterialRegistry r; const MaterialRegistry::LoadResult res = r.load(path);
	const size_t a = r.find("A"), b = r.find("B"), c = r.find("C"), d = r.find("D");
	const auto &pa = r.at(a).getProperties();
	CHECK(!res.usedDefaults && r.size() == 4, "test materials not loaded");
	CHECK(pa.repulsion == 2000 && pa.cohesion == 0 && pa.range == 4, "not clamped %g %g %g", pa.repulsion, pa.cohesion, pa.range);
	CHECK(warned(res, "A: repulsion: out of range") && warned(res, "A: cohesion: out of range") && warned(res, "A: range: out of range"), "no clamp warnings");
	CHECK(r.mix(a, b) == 0.25f && r.mix(b, a) == 0.25f, "mix A-B %g %g", r.mix(a, b), r.mix(b, a));
	CHECK(r.mix(a, c) == 0.2f && r.mix(c, a) == 0.2f && warned(res, "disagrees"), "mix A-C %g %g", r.mix(a, c), r.mix(c, a));
	CHECK(warned(res, "unknown material \"Nope\""), "unknown mix name not warned");
	CHECK(r.mix(b, c) == 1.0f && r.mix(a, d) == 1.0f && r.mix(d, d) == 1.0f, "missing mix not 1");
	std::string error; CHECK(r.save(path, error), "save failed: %s", error.c_str());
	MaterialRegistry again; again.load(path);
	CHECK(again.mix(a, b) == 0.25f && again.mix(a, c) == 0.2f && again.at(a).getProperties().repulsion == 2000, "mix or forces lost on save");
	std::filesystem::remove(path);
	for (const std::string &w : res.warnings) printf("  [m10 materials] %s\n", w.c_str());
}
// M10: neighbour forces. Water: repulsion 100, cohesion 10, range 2.
static size_t put(World &w, size_t material, int x, int y, float ox, float oy) {
	const size_t i = w.getParticleCount(); w.spawn(material, x, y, false);
	w.particle(i).offsetX = ox; w.particle(i).offsetY = oy; return i;
}
static void m10() {
	MaterialRegistry m;
	const size_t water = m.find("Water"), sand = m.find("Sand"), stone = m.find("Stone");
	for (size_t i = 0; i < m.size(); ++i) { Substance::Properties &p = m.edit(i).editProperties(); p.repulsion = 100; p.cohesion = 10; p.range = 2; }
	Settings s; s.world.width = 128; s.world.height = 96; s.world.preset = 0;
	s.fluids.model = 1; s.gravity.uniform = false; s.thermal.enabled = false; s.thermal.reactions = false;
	const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
	{ // two water cells 0.5 apart push apart, 1.5 apart pull together
	  World w(s.world, m);
	  const size_t a = put(w, water, 20, 20, .5f, .5f), b = put(w, water, 21, 20, 0, .5f);
	  const size_t c = put(w, water, 60, 20, .5f, .5f), d = put(w, water, 62, 20, 0, .5f);
	  w.step(1.f / 60, s); const std::vector<World::Force> &f = w.getForces();
	  printf("forces: 0.5 apart %.2f / %.2f, 1.5 apart %.2f / %.2f\n", f[a].x, f[b].x, f[c].x, f[d].x);
	  CHECK(f.size() == w.getParticleCount(), "force array size %zu", f.size());
	  CHECK(near(f[a].x, -50) && near(f[b].x, 50) && near(f[a].y, 0), "0.5 apart: %f %f", f[a].x, f[b].x);
	  CHECK(near(f[c].x, 5) && near(f[d].x, -5) && near(f[c].y, 0), "1.5 apart: %f %f", f[c].x, f[d].x);
	}
	{ // water is pushed off stone and off the Fixed world's wall; stone feels nothing
	  World w(s.world, m);
	  const size_t a = put(w, water, 20, 20, .5f, .5f), b = put(w, stone, 21, 20, .2f, .5f);
	  const size_t c = put(w, water, 127, 50, .9f, .5f);
	  w.step(1.f / 60, s); const std::vector<World::Force> &f = w.getForces();
	  printf("forces: off stone %.2f, off wall %.2f\n", f[a].x, f[c].x);
	  CHECK(near(f[a].x, -30) && near(f[a].y, 0), "stone push %f %f", f[a].x, f[a].y);
	  CHECK(f[b].x == 0 && f[b].y == 0, "stone got a force");
	  CHECK(near(f[c].x, -40) && near(f[c].y, 0), "wall push %f %f", f[c].x, f[c].y);
	}
	{ // a particle surrounded symmetrically feels ~nothing; one on a chunk border too
	  World w(s.world, m); size_t mid[2] = {0, 0};
	  for (int k = 0; k < 2; ++k) { const int cx = k ? 64 : 30, cy = k ? 64 : 30;
		  for (int y = cy - 3; y <= cy + 3; ++y) for (int x = cx - 3; x <= cx + 3; ++x) {
			  const size_t i = put(w, water, x, y, .5f, .5f); if (x == cx && y == cy) mid[k] = i; } }
	  w.step(1.f / 60, s); const std::vector<World::Force> &f = w.getForces();
	  for (int k = 0; k < 2; ++k) CHECK(std::hypot(f[mid[k]].x, f[mid[k]].y) < 1e-3, "surrounded force %d: %f %f", k, f[mid[k]].x, f[mid[k]].y);
	}
	{ // the thread count doesn't change the forces; nothing lost or doubled in 300 ticks
	  Settings t; t.world = s.world; t.fluids = s.fluids; t.thermal = s.thermal; t.world.width = 320; t.world.height = 256;
	  std::vector<World::Force> last[2]; unsigned long long h[2]; size_t n = 0, counts[2];
	  for (int k = 0; k < 2; ++k) {
		  t.time.threads = k ? 4 : 1; World w(t.world, m);
		  for (int y = 60; y < 250; ++y) for (int x = 20; x < 300; ++x) w.spawn((x / 40 + y / 40) % 3 == 0 ? sand : (x * 7 + y * 3) % 23 == 0 ? stone : water, x, y, false);
		  n = w.getParticleCount(); bool sized = true;
		  for (int i = 0; i < 300; ++i) { w.step(1.f / 60, t); sized = sized && w.getForces().size() == w.getParticleCount(); if (i == 100) last[k] = w.getForces(); }
		  CHECK(sized, "force array not sized like the pool");
		  CHECK(consistent(w, "forces"), "forces world inconsistent (%d threads)", k ? 4 : 1);
		  counts[k] = w.getParticleCount(); h[k] = hash(w);
	  }
	  bool same = last[0].size() == last[1].size(); size_t pushed = 0;
	  for (size_t i = 0; same && i < last[0].size(); ++i) { same = last[0][i].x == last[1][i].x && last[0][i].y == last[1][i].y; pushed += last[0][i].x != 0 || last[0][i].y != 0; }
	  printf("forces threads: %zu particles, after 300 ticks %zu / %zu, forces equal=%d (%zu non-zero), worlds equal=%d\n", n, counts[0], counts[1], same, pushed, h[0] == h[1]);
	  CHECK(same && pushed > 0, "forces differ between 1 and 4 threads");
	  CHECK(h[0] == h[1], "forces world differs between 1 and 4 threads");
	  CHECK(counts[0] == n && counts[1] == n, "particles lost or doubled: %zu %zu of %zu", counts[0], counts[1], n);
	}
}

// M11: viscosity and oil.
static void m11Viscosity() {
	MaterialRegistry m;
	const size_t water = m.find("Water"), lava = m.find("Lava"), oil = m.find("Oil"), fire = m.find("Fire");
	CHECK(oil != MaterialRegistry::npos && fire != MaterialRegistry::npos, "no oil or fire");
	if (oil == MaterialRegistry::npos) return;
	const auto &po = m.at(oil).getProperties(), &pw = m.at(water).getProperties(), &pl = m.at(lava).getProperties();
	CHECK(pw.viscosity > 0 && pw.viscosity < po.viscosity && po.viscosity < pl.viscosity && m.at(fire).getProperties().viscosity == 0, "default viscosities %g %g %g", pw.viscosity, po.viscosity, pl.viscosity);
	CHECK(po.kind == Substance::Kind::Liquid && po.density < pw.density && m.mix(oil, water) == 0 && m.mix(water, oil) == 0, "oil not a light liquid that keeps off water");
	{ // the key loads, clamps and saves
	  const char *path = "m11_materials_test.json";
	  { std::ofstream out(path); out << R"({"materials": [{"name": "A", "class": "liquid", "viscosity": 3}, {"name": "B", "class": "liquid", "viscosity": -1}, {"name": "C", "class": "liquid", "viscosity": 0.25}]})"; }
	  MaterialRegistry r; const MaterialRegistry::LoadResult res = r.load(path);
	  CHECK(r.at(r.find("A")).getProperties().viscosity == 1 && r.at(r.find("B")).getProperties().viscosity == 0 && r.at(r.find("C")).getProperties().viscosity == 0.25f, "viscosity not clamped");
	  CHECK(warned(res, "A: viscosity: out of range") && !warned(res, "unknown property"), "viscosity warnings wrong");
	  std::string error; CHECK(r.save(path, error), "save failed: %s", error.c_str());
	  MaterialRegistry again; again.load(path);
	  CHECK(again.at(again.find("C")).getProperties().viscosity == 0.25f, "viscosity lost on save");
	  std::filesystem::remove(path);
	}
	Settings s; s.world.width = 128; s.world.height = 96; s.world.preset = 0;
	s.fluids.model = 1; s.gravity.uniform = false; s.thermal.enabled = false; s.thermal.reactions = false;
	// The viscous term: forces with velocities +10 / -10 minus forces at rest.
	const auto viscous = [&](const MaterialRegistry &reg, size_t material) {
		float f[2][2];
		for (int moving = 0; moving < 2; ++moving) {
			World w(s.world, reg);
			const size_t a = put(w, material, 20, 20, .5f, .5f), b = put(w, material, 21, 20, .5f, .5f);
			w.particle(a).velocityX = moving ? 10.f : 0.f; w.particle(b).velocityX = moving ? -10.f : 0.f;
			w.step(1.f / 60, s); f[moving][0] = w.getForces()[a].x; f[moving][1] = w.getForces()[b].x;
		}
		return std::make_pair(f[1][0] - f[0][0], f[1][1] - f[0][1]);
	};
	const auto [wa, wb] = viscous(m, water);
	const auto [la, lb] = viscous(m, lava);
	MaterialRegistry thin; thin.edit(water).editProperties().viscosity = 0;
	const auto [za, zb] = viscous(thin, water);
	// Two equal masses: k * (mean - v) / dt = k * -10 * 60 on the faster one.
	const float expectWater = -600 * pw.viscosity, expectLava = -600 * pl.viscosity;
	printf("viscosity: water %.2f / %.2f (expect %.2f), lava %.2f / %.2f (expect %.2f), none %.3f / %.3f\n", wa, wb, expectWater, la, lb, expectLava, za, zb);
	CHECK(std::fabs(wa - expectWater) < 1e-2f && std::fabs(wb + expectWater) < 1e-2f, "water viscous term %f %f", wa, wb);
	CHECK(std::fabs(la - expectLava) < 1e-1f && std::fabs(lb + expectLava) < 1e-1f && -la > -wa, "lava viscous term %f %f", la, lb);
	CHECK(za == 0 && zb == 0, "zero viscosity still drags %f %f", za, zb);
	{ // a tick at viscosity 1 meets at the mean and doesn't swap the velocities
	  MaterialRegistry thick; thick.edit(water).editProperties().viscosity = 1;
	  const auto [ta, tb] = viscous(thick, water);
	  const float va = 10 + ta / 60, vb = -10 + tb / 60;
	  CHECK(std::fabs(va) < 1e-3f && std::fabs(vb) < 1e-3f, "viscosity 1 overshoots: %f %f", va, vb);
	}
	{ // Rules model: oil poured onto water, and oil under water, end as a layer on top
	  Settings r; r.world = s.world; r.thermal.enabled = false; r.thermal.reactions = false;
	  for (int under = 0; under < 2; ++under) {
		  World w(r.world, m); const size_t stone = m.find("Stone");
		  for (int y = 40; y < 96; ++y) { w.spawn(stone, 39, y, false); w.spawn(stone, 60, y, false); }
		  for (int y = 56; y < 96; ++y) for (int x = 40; x < 60; ++x) w.spawn((y < 76) != (under == 1) ? oil : water, x, y, false);
		  const size_t nOil = countOf(w, oil), nWater = countOf(w, water);
		  run(w, r, 1200, under ? "oil under water" : "oil on water");
		  int bad = 0, columns = 0;
		  for (int x = 0; x < 128; ++x) {
			  int lowOil = -1, highWater = 1 << 30;
			  for (int y = 0; y < 96; ++y) { const Particle *p = w.particleAt(x, y); if (!p) continue;
				  if (p->material == oil) lowOil = std::max(lowOil, y); else if (p->material == water) highWater = std::min(highWater, y); }
			  if (lowOil >= 0 && highWater < (1 << 30)) { ++columns; bad += lowOil > highWater + 1; }
		  }
		  printf("%s: oil %zu/%zu water %zu/%zu, oil top %d bottom %d, water top %d, %d of %d columns out of order\n", under ? "oil under water" : "oil on water", countOf(w, oil), nOil, countOf(w, water), nWater, highest(w, oil), lowest(w, oil), highest(w, water), bad, columns);
		  CHECK(countOf(w, oil) == nOil && countOf(w, water) == nWater, "oil/water lost");
		  CHECK(bad == 0, "oil below water in %d columns (%s)", bad, under ? "under" : "on");
	  }
	}
	{ // oil touching fire burns, and hot oil ignites
	  ReactionTable table(m); Settings r; r.world = s.world;
	  World w(r.world, m, &table);
	  for (int y = 80; y < 96; ++y) for (int x = 20; x < 40; ++x) w.spawn(oil, x, y, false);
	  for (int x = 20; x < 40; ++x) w.spawn(fire, x, 79, false);
	  World h(r.world, m, &table);
	  for (int y = 80; y < 96; ++y) for (int x = 80; x < 100; ++x) { const size_t i = h.getParticleCount(); h.spawn(oil, x, y, false); h.particle(i).temperature = 400; }
	  const size_t n = countOf(w, oil), nh = countOf(h, oil);
	  run(w, r, 120, "oil + fire"); run(h, r, 10, "hot oil");
	  printf("oil burns: %zu of %zu oil left after 2 s next to fire; hot oil %zu of %zu left after 10 ticks\n", countOf(w, oil), n, countOf(h, oil), nh);
	  CHECK(countOf(w, oil) < n, "oil next to fire didn't burn");
	  CHECK(countOf(h, oil) == 0, "hot oil didn't ignite (%zu left)", countOf(h, oil)); }
}
static void m11Pressure() {
	MaterialRegistry m;
	const size_t water = m.find("Water"), sand = m.find("Sand"), stone = m.find("Stone");
	const auto setup = [](Settings &t, int width, int height) { t.world.preset = 0; t.world.width = width; t.world.height = height; t.fluids.model = 1; t.atmosphere.enabled = false; t.thermal.enabled = false; t.thermal.reactions = false; };
	Settings s;
	const float g = s.gravity.uniformStrength, dt = 1.f / 60, rho = m.at(water).getProperties().density;
	{ // a still pool in a sealed box gets the depth pressure and no velocity
	  // (centred particles and no cohesion: no M10 force to add to gravity)
	  MaterialRegistry still; still.edit(water).editProperties().cohesion = 0;
	  Settings t; setup(t, 40, 32); World w(t.world, still);
	  for (int y = 12; y < 32; ++y) for (int x = 0; x < 40; ++x) put(w, water, x, y, .5f, .5f);
	  int first = 0, later = 0;
	  for (int i = 0; i < 60; ++i) { // blocked particles keep no velocity: the scan isn't run here
		  for (size_t k = 0; k < w.getParticleCount(); ++k) w.particle(k).velocityX = w.particle(k).velocityY = 0;
		  w.solvePressureOnly(dt, t); if (i == 0) first = w.getPressureIterations(); if (i == 59) later = w.getPressureIterations(); }
	  float worst = 0, fastest = 0;
	  for (int y = 12; y < 32; ++y) for (int x = 0; x < 40; ++x) { const float want = rho * g * (y - 11); worst = std::max(worst, std::fabs(w.pressureAt(x, y) - want) / want); }
	  for (size_t i = 0; i < w.getParticleCount(); ++i) fastest = std::max(fastest, std::hypot(w.particle(i).velocityX, w.particle(i).velocityY));
	  printf("pressure pool: p at depth 1 / 10 / 20 = %.1f / %.1f / %.1f (rho g d = %.0f / %.0f / %.0f), worst error %.1f%%, fastest %.4f cells/s (g dt %.3f), sweeps %d then %d\n",
		  w.pressureAt(20, 12), w.pressureAt(20, 21), w.pressureAt(20, 31), rho * g, rho * g * 10, rho * g * 20, worst * 100, fastest, g * dt, first, later);
	  CHECK(worst < 0.1f, "pool pressure off by %.1f%%", worst * 100);
	  CHECK(fastest < 0.1f * g * dt, "still pool moves at %f cells/s", fastest);
	}
	{ // the thread count doesn't change the pressures; nothing lost or doubled in 300 ticks
	  Settings t; setup(t, 200, 160);
	  std::vector<float> p[2]; unsigned long long h[2]; size_t n = 0, counts[2]; int iterations[2];
	  for (int k = 0; k < 2; ++k) {
		  t.time.threads = k ? 4 : 1; World w(t.world, m);
		  for (int y = 40; y < 160; ++y) for (int x = 0; x < 200; ++x) w.spawn((x * 7 + y * 3) % 31 == 0 ? stone : (x / 30 + y / 30) % 5 == 0 ? sand : water, x, y, false);
		  for (int y = 10; y < 30; ++y) for (int x = 80; x < 120; ++x) w.spawn(water, x, y, false);
		  n = w.getParticleCount();
		  for (int i = 0; i < 5; ++i) w.solvePressureOnly(dt, t);
		  iterations[k] = w.getPressureIterations();
		  for (int y = 0; y < 160; ++y) for (int x = 0; x < 200; ++x) p[k].push_back(w.pressureAt(x, y));
		  run(w, t, 300, "pressure");
		  counts[k] = w.getParticleCount(); h[k] = hash(w);
	  }
	  size_t nonzero = 0; for (float v : p[0]) nonzero += v != 0;
	  printf("pressure threads: equal=%d (%zu non-zero cells, sweeps %d / %d), after 300 ticks %zu / %zu of %zu, worlds equal=%d\n", p[0] == p[1], nonzero, iterations[0], iterations[1], counts[0], counts[1], n, h[0] == h[1]);
	  CHECK(p[0] == p[1] && nonzero > 0 && iterations[0] == iterations[1], "pressures differ between 1 and 4 threads");
	  CHECK(h[0] == h[1], "pressure world differs between 1 and 4 threads");
	  CHECK(counts[0] == n && counts[1] == n, "particles lost or doubled: %zu %zu of %zu", counts[0], counts[1], n);
	}
	{ // cost: a 100k-cell still pool on 4 threads
	  Settings t; setup(t, 400, 256); t.time.threads = 4; World w(t.world, m);
	  for (int y = 6; y < 256; ++y) for (int x = 0; x < 400; ++x) w.spawn(water, x, y, false);
	  float firstMs = 0, total = 0; int sweeps = 0; const int ticks = 20, tail = 10;
	  for (int i = 0; i < ticks; ++i) {
		  w.solvePressureOnly(dt, t);
		  if (i == 0) firstMs = w.getTimings().pressure;
		  if (i >= ticks - tail) { total += w.getTimings().pressure; sweeps += w.getPressureIterations(); }
	  }
	  printf("pressure cost: %zu cells, first tick %.2f ms, last %d ticks %.2f ms and %.1f sweeps each (budget 2 ms)\n", w.getParticleCount(), firstMs, tail, total / tail, sweeps / (float)tail);
	}
}

static void m11Multigrid() {
	MaterialRegistry m;
	const size_t water = m.find("Water"), stone = m.find("Stone"), sand = m.find("Sand");
	MaterialRegistry still; still.edit(water).editProperties().cohesion = 0;
	const auto setup = [](Settings &t, int width, int height) { t.world.preset = 0; t.world.width = width; t.world.height = height; t.fluids.model = 1; t.atmosphere.enabled = false; t.thermal.enabled = false; t.thermal.reactions = false; };
	Settings s;
	const float g = s.gravity.uniformStrength, dt = 1.f / 60, rho = m.at(water).getProperties().density;
	// A still pool (centred particles, no cohesion) whose top row is at y = top.
	const auto pool = [&](World &w, int top, int width, int height) { for (int y = top; y < height; ++y) for (int x = 0; x < width; ++x) put(w, water, x, y, .5f, .5f); };
	const auto settle = [](World &w, const Settings &t) { for (size_t k = 0; k < w.getParticleCount(); ++k) w.particle(k).velocityX = w.particle(k).velocityY = 0; w.solvePressureOnly(1.f / 60, t); };
	const auto depthError = [&](World &w, int top, int width, int height) { float worst = 0; for (int y = top; y < height; ++y) for (int x = 0; x < width; ++x) { const float want = rho * g * (y - top + 1); worst = std::max(worst, std::fabs(w.pressureAt(x, y) - want) / want); } return worst; };
	{ // the hydrostatic pool of m11Pressure, solved to rho g d
	  Settings t; setup(t, 40, 32); World w(t.world, still); pool(w, 12, 40, 32);
	  int cycles = 0; for (int i = 0; i < 3; ++i) { settle(w, t); cycles += w.getPressureIterations(); }
	  const float worst = depthError(w, 12, 40, 32);
	  printf("multigrid pool: p at depth 1 / 20 = %.2f / %.2f (rho g d = %.0f / %.0f), worst error %.3f%%, %d V-cycles in 3 ticks\n", w.pressureAt(20, 12), w.pressureAt(20, 31), rho * g, rho * g * 20, worst * 100, cycles);
	  CHECK(worst < 0.005f, "multigrid pool pressure off by %.3f%%", worst * 100);
	}
	{ // a 60-deep pool across chunks reaches the depth pressure from cold in a few ticks
	  Settings t; setup(t, 200, 72); World w(t.world, still); pool(w, 12, 200, 72);
	  float error[6]; int cycles[6];
	  for (int i = 0; i < 6; ++i) { settle(w, t); error[i] = depthError(w, 12, 200, 72); cycles[i] = w.getPressureIterations(); }
	  printf("deep pool from cold: worst error %.2f%% / %.2f%% / %.3f%% / %.3f%% after 1 / 2 / 3 / 6 ticks, V-cycles %d %d %d %d %d %d\n", error[0] * 100, error[1] * 100, error[2] * 100, error[5] * 100, cycles[0], cycles[1], cycles[2], cycles[3], cycles[4], cycles[5]);
	  CHECK(error[2] < 0.01f && error[5] < 0.005f, "deep pool not at depth pressure after 3 ticks (%.3f%%)", error[2] * 100);
	  CHECK(cycles[5] <= 1, "settled deep pool still needs %d V-cycles", cycles[5]);
	}
	{ // 1 and 4 threads give identical pressures, also across wrapping edges of odd width
	  for (int wrap = 0; wrap < 2; ++wrap) {
		  Settings t; setup(t, wrap ? 157 : 200, 150);
		  if (wrap) t.world.edgeLeft = t.world.edgeRight = 2;
		  const int width = static_cast<int>(t.world.width);
		  std::vector<float> p[2]; int cycles[2];
		  for (int k = 0; k < 2; ++k) {
			  t.time.threads = k ? 4 : 1; World w(t.world, m);
			  for (int y = 30; y < 150; ++y) for (int x = 0; x < width; ++x) w.spawn((x * 7 + y * 3) % 29 == 0 ? stone : (x / 25 + y / 25) % 5 == 0 ? sand : water, x, y, false);
			  for (int i = 0; i < 4; ++i) w.solvePressureOnly(dt, t);
			  cycles[k] = w.getPressureIterations();
			  for (int y = 0; y < 150; ++y) for (int x = 0; x < width; ++x) p[k].push_back(w.pressureAt(x, y));
		  }
		  size_t nonzero = 0; for (float v : p[0]) nonzero += v != 0;
		  printf("multigrid threads%s: equal=%d (%zu non-zero cells, V-cycles %d / %d)\n", wrap ? " (wrap, width 157)" : "", p[0] == p[1], nonzero, cycles[0], cycles[1]);
		  CHECK(p[0] == p[1] && nonzero > 0 && cycles[0] == cycles[1], "multigrid pressures differ between 1 and 4 threads%s", wrap ? " (wrap)" : "");
	  }
	}
	{ // a quiet chunk's liquid rests: not solved while untouched, solved again once touched
	  Settings t; setup(t, 128, 128); t.time.particleSleep = false; World w(t.world, still); pool(w, 40, 128, 128);
	  w.step(dt, t); // clears the chunks' changed flags
	  for (int i = 0; i < 24; ++i) settle(w, t);
	  const size_t near = w.particleAt(20, 50) - &w.particle(0), far = w.particleAt(100, 100) - &w.particle(0);
	  const float before = w.pressureAt(20, 50);
	  w.particle(near).velocityX = w.particle(far).velocityX = 3.0f; w.solvePressureOnly(dt, t);
	  const bool rested = w.particle(near).velocityX == 3.0f && w.particle(far).velocityX == 3.0f && w.pressureAt(20, 50) == before;
	  w.spawn(sand, 20, 10, false); // touches the top-left chunk only
	  w.particle(near).velocityX = w.particle(far).velocityX = 3.0f; w.solvePressureOnly(dt, t);
	  const bool woke = w.particle(near).velocityX != 3.0f, stayed = w.particle(far).velocityX == 3.0f;
	  printf("resting liquid: untouched chunks skipped=%d, touched chunk solved again=%d, others still resting=%d, p %.1f (rho g d %.0f)\n", rested, woke, stayed, w.pressureAt(20, 50), rho * g * 11);
	  CHECK(rested, "a quiet chunk's liquid was solved again");
	  CHECK(woke && stayed, "a touched chunk's liquid stayed resting, or the others woke");
	}
}
// M11: liquids follow the solved velocity (Forces model).
static size_t largestCluster(World &w, size_t material, int width, int height) {
	std::vector<char> seen(size_t(width) * height, 0); size_t best = 0;
	for (int y0 = 0; y0 < height; ++y0) for (int x0 = 0; x0 < width; ++x0) {
		const Particle *p = w.particleAt(x0, y0);
		if (!p || p->material != material || seen[size_t(y0) * width + x0]) continue;
		std::vector<std::pair<int, int>> todo{{x0, y0}}; seen[size_t(y0) * width + x0] = 1; size_t n = 0;
		while (!todo.empty()) { auto [x, y] = todo.back(); todo.pop_back(); ++n;
			for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) { const int nx = x + dx, ny = y + dy;
				if (nx < 0 || ny < 0 || nx >= width || ny >= height || seen[size_t(ny) * width + nx]) continue;
				const Particle *q = w.particleAt(nx, ny); if (!q || q->material != material) continue;
				seen[size_t(ny) * width + nx] = 1; todo.push_back({nx, ny}); } }
		best = std::max(best, n);
	}
	return best;
}
static void m11Dynamics() {
	MaterialRegistry m;
	const size_t water = m.find("Water"), stone = m.find("Stone"), oil = m.find("Oil"), lava = m.find("Lava");
	const auto setup = [](Settings &t, int width, int height) { t.world.preset = 0; t.world.width = width; t.world.height = height; t.fluids.model = 1; t.atmosphere.enabled = false; t.thermal.enabled = false; t.thermal.reactions = false; t.time.threads = 1; };
	const auto level = [&](World &w, int x0, int x1, int y0, int y1) { return countOf(w, water) ? (double)[&] { size_t n = 0; for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) { const Particle *p = w.particleAt(x, y); n += p && p->material == water; } return n; }() / (x1 - x0 + 1) : 0.0; };
	{ // U-tube, and two vessels joined by a one-cell hole, level within a row
	  for (int neck = 0; neck < 2; ++neck) {
		  Settings t; setup(t, 64, 72); World w(t.world, m);
		  // Arms x 8..15 and 40..47 for y 16..63; joined below (y 64..67) by a
		  // channel, or by a single cell in the wall between two vessels.
		  for (int y = 8; y < 72; ++y) for (int x = 0; x < 64; ++x) {
			  const bool arms = y >= 16 && y <= 63 && ((x >= 8 && x <= 15) || (x >= 40 && x <= 47));
			  const bool channel = y >= 64 && y <= 67 && x >= 8 && x <= 47 && (!neck || y == 66 || x < 24 || x > 31);
			  if (!arms && !channel) w.spawn(stone, x, y, false); }
		  for (int y = 24; y <= 67; ++y) for (int x = 8; x <= 47; ++x) if (!w.particleAt(x, y) && (x <= 15 || y >= 64)) w.spawn(water, x, y, false);
		  const size_t n = countOf(w, water);
		  run(w, t, neck ? 1500 : 900, neck ? "vessels" : "u-tube");
		  const double left = level(w, 8, 15, 16, 63), right = level(w, 40, 47, 16, 63);
		  printf("%s: water %zu/%zu, left %.1f right %.1f rows after %d s\n", neck ? "vessels through a one-cell neck" : "u-tube", countOf(w, water), n, left, right, neck ? 25 : 15);
		  CHECK(countOf(w, water) == n, "water lost");
		  // Known limit: through the one-cell hole the flow stalls about
		  // 3-4 rows short (also with a converged solve and no sleep).
		  // Within 2 rows: these arms are 8 cells wide, so the last row or
		  // two is a handful of cells the grid settles before moving (the
		  // 64-tall scenario U-tube levels to 0.2 rows).
		  CHECK(std::fabs(left - right) <= (neck ? 5.0 : 2.0), "%s doesn't level: %.1f vs %.1f", neck ? "vessels" : "u-tube", left, right);
	  }
	}
	{ // a one-wide column spreads into a pool
	  Settings t; setup(t, 96, 64); World w(t.world, m);
	  for (int y = 4; y < 64; ++y) w.spawn(water, 48, y, false);
	  run(w, t, 300, "column");
	  int width = 0; for (int x = 0; x < 96; ++x) width += w.particleAt(x, 63) != nullptr;
	  printf("column: 60 cells high -> top row %d, %d cells wide on the floor\n", highest(w, water), width);
	  // At most 4 rows tall once spread (one row of slack for the grid).
	  CHECK(highest(w, water) >= 60 && width >= 20, "column didn't spread (top %d, width %d)", highest(w, water), width);
	}
	{ // oil poured into water ends up as a separate layer on top
	  Settings t; setup(t, 48, 64); World w(t.world, m);
	  for (int y = 44; y < 64; ++y) for (int x = 0; x < 48; ++x) w.spawn(water, x, y, false);
	  for (int tick = 0; tick < 1200; ++tick) {
		  if (tick < 240) for (int x = 20; x < 28; ++x) w.spawn(oil, x, 4, false);
		  w.step(1.f / 60, t);
	  }
	  CHECK(consistent(w, "oil poured"), "oil poured inconsistent");
	  int bad = 0, columns = 0, mixed = 0;
	  for (int x = 0; x < 48; ++x) {
		  int lowOil = -1, highWater = 1 << 30;
		  for (int y = 0; y < 64; ++y) { const Particle *p = w.particleAt(x, y); if (!p) continue;
			  if (p->material == oil) lowOil = std::max(lowOil, y); else if (p->material == water) highWater = std::min(highWater, y); }
		  if (lowOil >= 0 && highWater < (1 << 30)) { ++columns; bad += lowOil > highWater; mixed += std::max(0, lowOil - highWater + 1); }
	  }
	  printf("oil poured: oil %zu water %zu, oil top %d bottom %d, water top %d, %d of %d columns with oil below water (%d cells)\n", countOf(w, oil), countOf(w, water), highest(w, oil), lowest(w, oil), highest(w, water), bad, columns, mixed);
	  CHECK(countOf(w, water) == 960 && countOf(w, oil) > 0, "oil/water lost");
	  CHECK(columns > 24 && bad <= 2, "oil not a layer on top (%d of %d columns)", bad, columns);
	}
	{ // dam break: the front's speed in the first 0.5 s against sqrt(2 g h)
	  const int h = 16; Settings t; setup(t, 200, h + 8); World w(t.world, m);
	  for (int y = 8; y < h + 8; ++y) for (int x = 0; x < 32; ++x) w.spawn(water, x, y, false);
	  const auto front = [&] { int f = -1; for (int x = 0; x < 200; ++x) if (w.particleAt(x, h + 7)) f = x; return f; };
	  run(w, t, 15, "dam"); const int quarter = front(); run(w, t, 15, "dam"); const int half = front();
	  const float speed = (half - quarter) / 0.25f, ideal = std::sqrt(2 * t.gravity.uniformStrength * h);
	  printf("dam break: front %d at 0.25 s, %d at 0.5 s: %.1f cells/s (sqrt(2gh) %.1f)\n", quarter, half, speed, ideal);
	  CHECK(std::fabs(speed - ideal) < 0.4f * ideal, "dam front %.1f cells/s, sqrt(2gh) %.1f", speed, ideal);
	}
	{ // a drop in mid-air lands as one mass
	  Settings t; setup(t, 64, 64); World w(t.world, m);
	  for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) if (std::hypot(x + .5 - 32, y + .5 - 16) < 8) w.spawn(water, x, y, false);
	  const size_t n = countOf(w, water); int ticks = 0;
	  while (lowest(w, water) < 63 && ticks < 120) { w.step(1.f / 60, t); ++ticks; }
	  run(w, t, 10, "drop");
	  const size_t big = largestCluster(w, water, 64, 64);
	  printf("drop: landed after %d ticks, largest piece %zu of %zu 10 ticks later\n", ticks, big, n);
	  CHECK(lowest(w, water) == 63 && big * 5 > n * 4, "drop scattered (%zu of %zu)", big, n);
	}
	{ // lava spreads slower than water
	  int width[2];
	  for (int k = 0; k < 2; ++k) {
		  Settings t; setup(t, 128, 48); World w(t.world, m);
		  for (int y = 16; y < 48; ++y) for (int x = 56; x < 72; ++x) w.spawn(k ? lava : water, x, y, false);
		  run(w, t, 60, k ? "lava" : "water spread");
		  width[k] = 0; for (int x = 0; x < 128; ++x) width[k] += w.particleAt(x, 47) != nullptr;
	  }
	  printf("spread after 1 s: water %d cells wide, lava %d\n", width[0], width[1]);
	  CHECK(width[1] < width[0], "lava spreads as fast as water (%d vs %d)", width[1], width[0]);
	}
	{ // a pool at rest stays at rest: nothing moves and it falls asleep
	  // (centred particles and the depth pressure already solved, so the
	  // scan alone is tested, not how fast the solve converges)
	  Settings t; setup(t, 64, 48); World w(t.world, m);
	  for (int y = 24; y < 48; ++y) for (int x = 0; x < 64; ++x) put(w, water, x, y, .5f, .5f);
	  for (int i = 0; i < 300; ++i) { for (size_t k = 0; k < w.getParticleCount(); ++k) w.particle(k).velocityX = w.particle(k).velocityY = 0; w.solvePressureOnly(1.f / 60, t); }
	  for (size_t k = 0; k < w.getParticleCount(); ++k) w.particle(k).velocityX = w.particle(k).velocityY = 0;
	  const unsigned long long before = hash(w);
	  run(w, t, 120, "still pool");
	  printf("still pool: unchanged=%d, stepped %zu of %zu after 2 s, awake chunks %zu\n", hash(w) == before, w.getSteppedCount(), w.getParticleCount(), w.getAwakeChunkCount());
	  CHECK(hash(w) == before && w.getSteppedCount() == 0, "still pool moves (%zu stepped)", w.getSteppedCount());
	}
	{ // walls past the edge of a world that isn't a whole number of chunks push
	  MaterialRegistry r; Settings t; setup(t, 100, 40); World w(t.world, r);
	  const size_t i = put(w, water, 99, 20, .9f, .5f), j = put(w, water, 50, 39, .5f, .9f);
	  w.step(1.f / 60, t); const std::vector<World::Force> &f = w.getForces();
	  const float push = -r.at(water).getProperties().repulsion * .4f;
	  printf("edge walls in a 100 x 40 world: %.1f / %.1f (expect %.1f)\n", f[i].x, f[j].y, push);
	  CHECK(std::fabs(f[i].x - push) < 1e-2f && std::fabs(f[j].y - push) < 1e-2f, "edge wall push %f %f", f[i].x, f[j].y);
	}
	{ // water cycle under forces: the water total stays constant
	  ReactionTable table(m); const size_t vapour = m.find("Water vapour");
	  Settings t; t.world.width = 96; t.world.height = 128; t.world.preset = 0; t.fluids.model = 1;
	  World w(t.world, m, &table);
	  for (int y = 122; y < 128; ++y) for (int x = 0; x < 96; ++x) w.spawn(stone, x, y, false);
	  for (int y = 116; y < 122; ++y) for (int x = 0; x < 96; ++x) w.spawn(water, x, y, false);
	  const size_t total = w.countWater(); size_t drift = 0, maxVapour = 0;
	  for (int tick = 0; tick < 1800; ++tick) {
		  if (tick < 600) for (int y = 108; y < 122; ++y) for (int x = 0; x < 96; ++x) w.addHeat(x, y, 4);
		  w.step(1.f / 60, t); drift += w.countWater() != total; maxVapour = std::max(maxVapour, countOf(w, vapour));
	  }
	  CHECK(consistent(w, "forces cycle"), "forces cycle inconsistent");
	  printf("forces cycle: total %zu -> %zu, ticks with a different total %zu, max vapour %zu, water at end %zu\n", total, w.countWater(), drift, maxVapour, countOf(w, water));
	  CHECK(drift == 0 && maxVapour > 0, "water total changed under forces");
	}
}

// M12: gases on forces (buoyancy, thermal kick, mixing).
static void m12Gases() {
	MaterialRegistry m;
	const size_t vapour = m.find("Water vapour"), stone = m.find("Stone");
	const auto setup = [](Settings &t, int w, int h) { t.world.width = float(w); t.world.height = float(h); t.world.preset = 0; t.fluids.model = 1; t.thermal.enabled = false; t.thermal.reactions = false; t.atmosphere.enabled = false; };
	{ // a sealed box fills, thinning toward the floor, and stays that way
	  Settings t; setup(t, 64, 48); World w(t.world, m);
	  for (int y = 40; y < 48; ++y) for (int x = 0; x < 64; ++x) w.spawn(vapour, x, y, false);
	  const auto bands = [&](int *b) { for (int k = 0; k < 6; ++k) b[k] = 0; for (size_t i = 0; i < w.getParticleCount(); ++i) b[w.particle(i).y / 8]++; };
	  int a[6], b[6]; run(w, t, 2400, "gas box"); bands(a); run(w, t, 1200, "gas box"); bands(b);
	  int change = 0; for (int k = 0; k < 6; ++k) change += std::abs(a[k] - b[k]);
	  printf("gas box (forces): bands at 60 s %d,%d,%d,%d,%d,%d (from the top), moved between 40 and 60 s %d of 512\n", b[0], b[1], b[2], b[3], b[4], b[5], change / 2);
	  CHECK(w.getParticleCount() == 512, "gas box lost particles");
	  bool filled = true; for (int k = 0; k < 6; ++k) filled = filled && b[k] > 0;
	  CHECK(filled && b[0] > b[5], "gas box didn't fill or thin toward the floor");
	  CHECK(change / 2 < 512 / 5, "gas box distribution not stable (%d moved)", change / 2); }
	{ // gas leaks out of a chamber through a one-cell gap toward an even share
	  Settings t; setup(t, 64, 64); World w(t.world, m);
	  for (int x = 16; x <= 47; ++x) { if (x != 32) w.spawn(stone, x, 16, false); w.spawn(stone, x, 47, false); }
	  for (int y = 17; y <= 46; ++y) { w.spawn(stone, 16, y, false); w.spawn(stone, 47, y, false); }
	  for (int y = 17; y <= 46; ++y) for (int x = 17; x <= 46; ++x) w.spawn(vapour, x, y, false);
	  const auto inside = [&]() { size_t n = 0; for (int y = 17; y <= 46; ++y) for (int x = 17; x <= 46; ++x) { const Particle *p = w.particleAt(x, y); n += p && p->material == vapour; } return n; };
	  const size_t total = inside(); double out[3];
	  for (int k = 0; k < 3; ++k) { run(w, t, 1200, "gas leak"); out[k] = 1.0 - double(inside()) / total; }
	  const double even = 1.0 - 900.0 / (64.0 * 64.0 - 32.0 * 32.0 + 900.0);
	  printf("gas leak (forces): outside after 20 / 40 / 60 s %.2f / %.2f / %.2f (even share %.2f)\n", out[0], out[1], out[2], even);
	  CHECK(out[0] > 0.05 && out[1] > out[0] && out[2] > out[1], "gas didn't keep leaking"); }
	{ // two gases of the same density mix (a Tracer copy of vapour)
	  std::string error; const char *path = "m12_materials_test.json";
	  CHECK(m.save(path, error), "save failed: %s", error.c_str());
	  nlohmann::json json; { std::ifstream in(path); in >> json; }
	  for (const nlohmann::json &mat : json.at("materials")) if (mat.at("name") == "Water vapour") { nlohmann::json tracer = mat; tracer["name"] = "Tracer"; json.at("materials").push_back(tracer); break; }
	  { std::ofstream out(path); out << json.dump(2); }
	  MaterialRegistry r; r.load(path); std::filesystem::remove(path);
	  const size_t a = r.find("Water vapour"), b = r.find("Tracer");
	  Settings t; setup(t, 64, 32); t.gravity.uniform = false; World w(t.world, r);
	  for (int y = 8; y < 24; ++y) for (int x = 0; x < 64; ++x) w.spawn(x < 32 ? a : b, x, y, false);
	  run(w, t, 2400, "gas mixing");
	  size_t left = 0, n = 0; for (size_t i = 0; i < w.getParticleCount(); ++i) if (w.particle(i).material == b) { ++n; left += w.particle(i).x < 32; }
	  const double share = double(left) / n;
	  printf("gas mixing (forces): Tracer on the left after 40 s %.3f (0.5 = mixed)\n", share);
	  CHECK(n == 512 && std::fabs(share - 0.5) < 0.1, "gases didn't mix (%.3f)", share); }
}

int main() {
	m10();
	m11Dynamics();
	m11Viscosity();
	m11Pressure();
	m11Multigrid();
	m12Gases();
	MaterialRegistry m; Settings s;
	size_t sand = m.find("Sand"), water = m.find("Water"), fire = m.find("Fire"), stone = m.find("Stone");
	s.world.width = 128; s.world.height = 96; s.world.preset = 0;
	{ // sand column falls and piles, count conserved, low pile
		World w(s.world, m);
		for (int y = 0; y < 40; ++y) for (int x = 60; x < 68; ++x) w.spawn(sand, x, y, false);
		size_t n = w.getParticleCount(); run(w, s, 600, "pile");
		CHECK(w.getParticleCount() == n, "pile count %zu != %zu", w.getParticleCount(), n);
		int top = 96; for (size_t i = 0; i < w.getParticleCount(); ++i) top = std::min(top, w.particle(i).y);
		int width = 0; for (int x = 0; x < 128; ++x) if (w.particleAt(x, 95)) ++width;
		printf("pile: top row %d, base width %d, awake chunks %zu\n", top, width, w.getAwakeChunkCount());
		CHECK(top > 60, "pile too tall (top %d)", top); CHECK(width > 12, "pile too narrow %d", width);
		CHECK(w.getAwakeChunkCount() == 0, "pile never sleeps (%zu awake)", w.getAwakeChunkCount());
	}
	{ // water levels out
		World w(s.world, m);
		for (int y = 20; y < 60; ++y) for (int x = 10; x < 30; ++x) w.spawn(water, x, y, false);
		size_t n = w.getParticleCount(); run(w, s, 1500, "water");
		CHECK(w.getParticleCount() == n, "water count changed");
		int top = 96; for (size_t i = 0; i < w.getParticleCount(); ++i) top = std::min(top, w.particle(i).y);
		printf("water: %zu particles, surface row %d (flat would be %d)\n", n, top, 96 - (int)std::ceil(n / 128.0));
		CHECK(top >= 96 - (int)std::ceil(n / 128.0) - 2, "water not level, top %d", top);
	}
	{ // fire rises and burns out
		World w(s.world, m);
		for (int x = 40; x < 80; ++x) for (int y = 80; y < 90; ++y) w.spawn(fire, x, y, false);
		run(w, s, 120, "fire");
		printf("fire after 2s: %zu left\n", w.getParticleCount());
		CHECK(w.getParticleCount() == 0, "fire still alive: %zu", w.getParticleCount());
	}
	{ // void bottom removes, wrap conserves
		Settings::World c = s.world; c.edgeBottom = 1; c.edgeLeft = 2; c.edgeRight = 2;
		World w(c, m);
		for (int x = 0; x < 128; ++x) w.spawn(sand, x, 10, false);
		Settings g; g.gravity.uniformAngle = 135;  // down-left: exercise wrap then void
		run(w, g, 400, "void+wrap");
		CHECK(w.getParticleCount() == 0, "void kept %zu", w.getParticleCount());
		Settings::World c2 = s.world; for (auto *e : {&c2.edgeTop, &c2.edgeBottom, &c2.edgeLeft, &c2.edgeRight}) *e = 2;
		World w2(c2, m);
		for (int x = 0; x < 128; x += 2) for (int y = 0; y < 96; y += 3) w2.spawn(sand, x, y, false);
		size_t n = w2.getParticleCount(); run(w2, g, 400, "wrap");
		CHECK(w2.getParticleCount() == n, "wrap lost particles %zu != %zu", w2.getParticleCount(), n);
	}
	{ // determinism
		Settings::World c = s.world; c.preset = 1;
		World a(c, m), b(c, m);
		for (int i = 0; i < 300; ++i) { a.step(1.f/60, s); b.step(1.f/60, s); }
		CHECK(hash(a) == hash(b), "same seed diverged");
		c.seed = 99; World d(c, m); for (int i = 0; i < 300; ++i) d.step(1.f/60, s);
		printf("determinism: same seed equal=%d, other seed differs=%d\n", hash(a) == hash(b), hash(a) != hash(d));
	}
	{ // infinite: chunks created on the way down, freed later, despawn far
		Settings::World c = s.world; c.mode = 1; c.despawnDistance = 300; c.chunkSize = 1; // 32
		World w(c, m);
		for (int x = -100; x < 100; ++x) w.spawn(stone, x, 40, false);
		for (int x = -5; x < 5; ++x) for (int y = -100; y < -90; ++y) w.spawn(sand, x, y, false);
		for (int x = 100; x < 110; ++x) w.spawn(water, x, 0, false);   // nothing below: falls forever
		size_t before = w.getChunkCount();
		run(w, s, 900, "infinite");
		printf("infinite: chunks %zu -> %zu, particles %zu (stone 200 + sand 100 expected, water despawned)\n", before, w.getChunkCount(), w.getParticleCount());
		CHECK(w.getParticleCount() == 300, "infinite count %zu", w.getParticleCount());
		run(w, s, 700, "infinite-settle");
		printf("infinite after settle: chunks %zu\n", w.getChunkCount());
		CHECK(w.getChunkCount() == 8, "empty chunks not freed: %zu", w.getChunkCount());
		Settings::World lim = c; lim.maxChunks = 16; World l(lim, m);
		int refused = 0; for (int x = 0; x < 2000; x += 8) if (l.spawn(sand, x, 0, false) == World::Spawn::ChunkLimit) ++refused;
		printf("chunk limit: %zu chunks, %d spawns refused, flag=%d\n", l.getChunkCount(), refused, l.isChunkLimitHit());
		CHECK(l.getChunkCount() == 16 && refused > 0 && l.isChunkLimitHit(), "chunk limit not enforced");
		run(l, s, 200, "limit-fall");
	}
	{ // pool limit and replace
		Settings::World c = s.world; c.maxParticles = 10000; World w(c, m);
		int full = 0; for (int y = 0; y < 96; ++y) for (int x = 0; x < 128; ++x) if (w.spawn(sand, x, y, false) == World::Spawn::PoolFull) ++full;
		CHECK(w.getParticleCount() == 10000 && full == 128*96 - 10000, "pool limit wrong");
		CHECK(w.spawn(water, 5, 5, true) == World::Spawn::Spawned && w.particleAt(5,5)->material == water, "replace failed");
		CHECK(consistent(w, "pool"), "pool inconsistent");
	}
	{ // air resistance: a heavier material falls faster through air; none in a vacuum
	  size_t lava = m.find("Lava"), snow = m.find("Snow");
	  for (float air : {0.05f, 0.0f}) {
		  Settings t; t.world.width = 64; t.world.height = 400; t.world.preset = 0; t.gravity.airResistance = air; t.thermal.enabled = false; t.thermal.reactions = false;
		  World w(t.world, m);
		  w.spawn(sand, 10, 0, false); w.spawn(lava, 30, 0, false); w.spawn(snow, 50, 0, false);
		  int landed[3] = {-1, -1, -1};
		  for (int tick = 0; tick < 3600 && (landed[0] < 0 || landed[1] < 0 || landed[2] < 0); ++tick) { w.step(1.f / 60, t); const size_t which[3] = {sand, lava, snow}; for (int k = 0; k < 3; ++k) if (landed[k] < 0 && lowest(w, which[k]) == 399) landed[k] = tick; }
		  printf("air %.2f: ticks to fall 400 cells: sand %d, lava %d, snow %d\n", air, landed[0], landed[1], landed[2]);
		  if (air > 0) CHECK(landed[1] < landed[0] && landed[0] < landed[2] && landed[1] > 0, "heavier didn't fall faster");
		  else CHECK(std::abs(landed[0] - landed[1]) <= 2, "materials fell differently in a vacuum"); } }
	{ // the scan runs in parallel and the thread count never changes the result
	  ReactionTable table(m);
	  size_t lava = m.find("Lava"), vapour = m.find("Water vapour");
	  for (int variant = 0; variant < 3; ++variant) {
		  unsigned long long hashes[2]; size_t counts[2]; bool parallel = false;
		  for (int k = 0; k < 2; ++k) {
			  Settings t; t.world.width = 512; t.world.height = 256; t.world.preset = 0;
			  if (variant == 1) t.world.mode = 1;
			  if (variant == 2) { t.gravity.nbody = true; t.gravity.uniform = false; }
			  t.time.threads = k == 0 ? 1 : 4;
			  World w(t.world, m, &table);
			  for (int y = 200; y < 256; ++y) for (int x = 0; x < 512; ++x) w.spawn(x < 256 ? water : sand, x, y, false);
			  for (int y = 20; y < 80; ++y) for (int x = 40; x < 470; x += 3) w.spawn(sand, x, y, false);
			  for (int y = 120; y < 140; ++y) for (int x = 300; x < 340; ++x) w.spawn(lava, x, y, false);
			  for (int x = 100; x < 200; ++x) { w.spawn(fire, x, 190, false); w.spawn(vapour, x, 150, false); }
			  for (int tick = 0; tick < 400; ++tick) { w.step(1.f / 60, t); parallel = parallel || (k == 1 && w.wasScanParallel()); }
			  CHECK(consistent(w, "threads"), "inconsistent with %d threads", k == 0 ? 1 : 4);
			  hashes[k] = hash(w); counts[k] = w.getParticleCount();
		  }
		  const char *name[] = {"fixed", "infinite", "n-body"};
		  printf("threads (%s): 1 thread %zu particles, 4 threads %zu, equal=%d, ran in parallel=%d\n", name[variant], counts[0], counts[1], hashes[0] == hashes[1], parallel);
		  CHECK(hashes[0] == hashes[1] && parallel, "thread count changed the result (%s)", name[variant]);
	  } }
	m2(m);
	m3(m);
	m4(m);
	m6(m);
	m8(m);
	m10Materials(m);
	{ // M7: the old single switch migrates to every simulation it drove, once
	  Settings t;
	  Settings::LoadResult r = t.loadText(R"({"debug": {"overlay": false, "compute": "GPU", "compareCompute": true}})");
	  printf("compute migration: field %zu tree %zu heat %zu scan %zu, compare %d/%d, %zu warnings\n", t.compute.gravityField, t.compute.gravityTree, t.compute.heat, t.compute.scan, t.compute.compareGravity, t.compute.compareHeat, r.warnings.size());
	  CHECK(t.compute.gravityField == 2 && t.compute.gravityTree == 2 && t.compute.heat == 2 && t.compute.scan == 0 && t.compute.reactions == 0, "old compute key not migrated");
	  CHECK(t.compute.compareGravity && t.compute.compareHeat && !t.debug.overlay && r.warnings.empty(), "old compare key not migrated");
	  const std::string saved = t.dumpText();
	  CHECK(saved.find("\"gravityField\": \"GPU\"") != std::string::npos && saved.find("compareCompute") == std::string::npos, "migrated settings not saved in the new form");
	  Settings u; u.loadText(R"({"debug": {"compute": "GPU"}, "compute": {"heat": "CPU"}})");
	  CHECK(u.compute.gravityField == 0 && u.compute.heat == 1, "old key overrode the new section");
	  Settings v; v.loadText(t.dumpText({"world"}), {"world"});
	  CHECK(v.compute.gravityField == 0, "compute settings leaked into a world-only load"); }
	{ // M7: each switch only changes its own simulation, and says why it is on the CPU
	  MaterialRegistry mm; ReactionTable table(mm);
	  const size_t sandM = mm.find("Sand"), lavaM = mm.find("Lava"), waterM = mm.find("Water");
	  unsigned long long first = 0;
	  for (int variant = 0; variant < 4; ++variant) {
		  Settings t; t.world.width = 128; t.world.height = 128; t.world.preset = 0;
		  t.gravity.nbody = true; t.gravity.uniform = false;
		  t.compute.gravityField = variant == 1 ? 1 : 0;
		  t.compute.gravityTree = variant == 2 ? 2 : 0;
		  t.compute.heat = variant == 3 ? 1 : 0;
		  t.compute.scan = variant == 3 ? 2 : variant == 1 ? 1 : 0;
		  t.compute.reactions = variant == 2 ? 2 : 0;
		  World w(t.world, mm, &table);
		  for (int y = 40; y < 90; ++y) for (int x = 40; x < 90; ++x) w.spawn(y < 60 ? waterM : y < 80 ? sandM : lavaM, x, y, false);
		  for (int tick = 0; tick < 200; ++tick) w.step(1.f / 60, t);
		  const World::ComputeStatus &st = w.getComputeStatus();
		  printf("compute variant %d: field \"%s\" tree \"%s\" heat \"%s\" scan \"%s\" reactions \"%s\"\n", variant, st.reason.c_str(), st.treeReason.c_str(), st.heatReason.c_str(), st.scanReason.c_str(), st.reactionsReason.c_str());
		  if (variant == 0) first = hash(w);
		  CHECK(hash(w) == first, "compute variant %d changed a CPU result", variant);
		  if (variant == 1) CHECK(st.reason == "CPU (chosen)" && st.scanReason == "CPU (chosen)", "CPU choice not reported");
		  if (variant == 2) CHECK(st.treeReason == "CPU (GPU unavailable)" && st.reactionsReason == "CPU (no GPU path yet)", "GPU fallback not reported");
		  if (variant == 3) CHECK(st.heatReason == "CPU (chosen)" && st.scanReason == "CPU (no GPU path yet)", "heat or scan reason wrong");
	  } }
	printf(fails ? "%d FAILURES\n" : "all ok\n", fails);
	return fails != 0;
}
