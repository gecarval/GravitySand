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
	printf(fails ? "%d FAILURES\n" : "all ok\n", fails);
	return fails != 0;
}
