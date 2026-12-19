#include "World.hpp"
#include <cstdio>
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
	  CHECK(t.parse(std::string(ReactionTable::defaults()), m, warnings) && warnings.empty() && t.size() == 11, "default reactions: %zu warnings", warnings.size());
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
int main() {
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
	m2(m);
	m3(m);
	printf(fails ? "%d FAILURES\n" : "all ok\n", fails);
	return fails != 0;
}
