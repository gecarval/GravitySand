// World files, brush-stroke undo and particle tracking (M6). Part of World,
// kept in its own file.
//
// File layout (little-endian, version 2):
//   "GSNDWRLD" u32 version
//   u32 n, settings JSON (physics sections only)
//   u32 n, then n x (u16 length, material name)
//   u64 tick, u8 parity, 4 x u64 random state
//   u32 n, then n x (f64 x, f64 y, f32 mass)          attractors
//   u32 n, then n x (5 x i32: x, y, awake, empty, heat) chunks
//   u64 n, then n x Particle (40 bytes, as in memory; version 2: a body's
//          grains are written loose with absolute velocities, so the first
//          labelling after a load gives each body its momentum back)
//   u64 FNV-1a of everything before it
#include "World.hpp"

#include "Profiler.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace {

constexpr char			magic[8] = {'G', 'S', 'N', 'D', 'W', 'R', 'L', 'D'};
constexpr std::uint32_t version = 2;
constexpr std::uint64_t maxParticlesInFile = 64ull * 1024 * 1024;

class Writer {
  private:
	std::string _bytes;

  public:
	template <typename T> void put(const T &value) {
		_bytes.append(reinterpret_cast<const char *>(&value), sizeof(T));
	}
	void put(const std::string &text, bool shortLength) {
		if (shortLength)
			put(static_cast<std::uint16_t>(text.size()));
		else
			put(static_cast<std::uint32_t>(text.size()));
		_bytes += text;
	}
	void raw(const void *data, std::size_t size) {
		_bytes.append(static_cast<const char *>(data), size);
	}
	const std::string &bytes() const { return _bytes; }
};

class Reader {
  private:
	const std::string &_bytes;
	std::size_t		   _at = 0;
	bool			   _ok = true;

  public:
	explicit Reader(const std::string &bytes) : _bytes(bytes) {}
	template <typename T> T get() {
		T value{};
		if (_at + sizeof(T) > _bytes.size()) {
			_ok = false;
			return value;
		}
		std::memcpy(&value, _bytes.data() + _at, sizeof(T));
		_at += sizeof(T);
		return value;
	}
	std::string text(bool shortLength) {
		const std::size_t length = shortLength ? get<std::uint16_t>()
											   : get<std::uint32_t>();
		if (!_ok || _at + length > _bytes.size()) {
			_ok = false;
			return {};
		}
		std::string value = _bytes.substr(_at, length);
		_at += length;
		return value;
	}
	bool raw(void *data, std::size_t size) {
		if (_at + size > _bytes.size()) return _ok = false;
		std::memcpy(data, _bytes.data() + _at, size);
		_at += size;
		return true;
	}
	bool		ok() const { return _ok; }
	std::size_t at() const { return _at; }
};

std::uint64_t fnv(const char *data, std::size_t size) {
	std::uint64_t hash = 1469598103934665603ull;
	for (std::size_t i = 0; i < size; ++i)
		hash = (hash ^ static_cast<unsigned char>(data[i])) * 1099511628211ull;
	return hash;
}

} // namespace

// Written to a temporary file and renamed, so a crash never leaves half a
// world behind.
bool World::save(const std::string &path, const std::string &settingsText,
				 std::string &error) const {
	PROFILE_ZONE("World::save");
	Writer out;
	out.raw(magic, sizeof(magic));
	out.put(version);
	out.put(settingsText, false);
	out.put(static_cast<std::uint32_t>(_materials.size()));
	for (std::size_t i = 0; i < _materials.size(); ++i)
		out.put(_materials.at(i).getName(), true);
	out.put(_tick);
	out.put(_parity);
	std::uint64_t state[4];
	_random.getState(state);
	for (std::uint64_t word : state) out.put(word);
	out.put(static_cast<std::uint32_t>(_attractors.size()));
	for (const GravityField::Mass &attractor : _attractors) {
		out.put(attractor.x);
		out.put(attractor.y);
		out.put(attractor.mass);
	}
	const std::vector<Chunk *> chunks = sortedChunks();
	out.put(static_cast<std::uint32_t>(chunks.size()));
	for (const Chunk *chunk : chunks)
		for (std::int32_t value : {chunk->chunkX, chunk->chunkY,
								   static_cast<std::int32_t>(chunk->awake),
								   static_cast<std::int32_t>(chunk->emptyTicks),
								   static_cast<std::int32_t>(chunk->heat)})
			out.put(value);
	// A body's grains move relative to it: write them loose, with the
	// body's velocity added, so bodies come back moving (version 2).
	std::vector<Particle> written = _particles;
	for (Particle &particle : written) {
		if (const Body *body = bodyOf(particle)) {
			particle.velocityX += body->velocityX;
			particle.velocityY += body->velocityY;
		}
		particle.body = 0;
	}
	out.put(static_cast<std::uint64_t>(written.size()));
	out.raw(written.data(), written.size() * sizeof(Particle));
	out.put(fnv(out.bytes().data(), out.bytes().size()));

	const std::filesystem::path target(path);
	const std::string			temporary = path + ".tmp";
	std::error_code				code;
	if (target.has_parent_path())
		std::filesystem::create_directories(target.parent_path(), code);
	{
		std::ofstream file(temporary, std::ios::binary);
		file.write(out.bytes().data(),
				   static_cast<std::streamsize>(out.bytes().size()));
		if (!file) {
			error = "can't write " + temporary;
			return false;
		}
	}
	std::filesystem::rename(temporary, target, code);
	if (code) error = code.message();
	return !code;
}

bool World::readFile(const std::string &path, SavedWorld &saved,
					 std::string &error) {
	PROFILE_ZONE("World::readFile");
	std::ifstream file(path, std::ios::binary);
	if (!file) {
		error = "can't open " + path;
		return false;
	}
	const std::string bytes((std::istreambuf_iterator<char>(file)),
							std::istreambuf_iterator<char>());
	if (bytes.size() < sizeof(magic) + 4 + 8 ||
		std::memcmp(bytes.data(), magic, sizeof(magic)) != 0) {
		error = "not a GravitySand world file";
		return false;
	}
	std::uint64_t stored = 0;
	std::memcpy(&stored, bytes.data() + bytes.size() - 8, 8);
	if (fnv(bytes.data(), bytes.size() - 8) != stored) {
		error = "the file is damaged (checksum mismatch)";
		return false;
	}
	Reader in(bytes);
	char head[sizeof(magic)];
	in.raw(head, sizeof(head));
	const std::uint32_t fileVersion = in.get<std::uint32_t>();
	if (fileVersion != version) {
		error = "made by another version (" + std::to_string(fileVersion) +
				", this one reads " + std::to_string(version) + ")";
		return false;
	}
	SavedWorld result;
	result.settings = in.text(false);
	const std::uint32_t materials = in.get<std::uint32_t>();
	for (std::uint32_t i = 0; i < materials && in.ok(); ++i)
		result.materials.push_back(in.text(true));
	result.tick = in.get<std::uint64_t>();
	result.parity = in.get<std::uint8_t>() & 1u;
	for (std::uint64_t &word : result.random) word = in.get<std::uint64_t>();
	const std::uint32_t attractors = in.get<std::uint32_t>();
	for (std::uint32_t i = 0; i < attractors && in.ok(); ++i) {
		GravityField::Mass mass{};
		mass.x = in.get<double>();
		mass.y = in.get<double>();
		mass.mass = in.get<float>();
		result.attractors.push_back(mass);
	}
	const std::uint32_t chunks = in.get<std::uint32_t>();
	for (std::uint32_t i = 0; i < chunks && in.ok(); ++i) {
		SavedWorld::ChunkState chunk{};
		chunk.x = in.get<std::int32_t>();
		chunk.y = in.get<std::int32_t>();
		chunk.awake = in.get<std::int32_t>();
		chunk.emptyTicks = in.get<std::int32_t>();
		chunk.heat = in.get<std::int32_t>();
		result.chunks.push_back(chunk);
	}
	const std::uint64_t particles = in.get<std::uint64_t>();
	if (!in.ok() || particles > maxParticlesInFile ||
		in.at() + particles * sizeof(Particle) + 8 != bytes.size()) {
		error = "the file is damaged (sizes don't add up)";
		return false;
	}
	result.particles.resize(particles);
	in.raw(result.particles.data(), particles * sizeof(Particle));
	saved = std::move(result);
	return true;
}

bool World::insertRaw(const Particle &particle) {
	if (_particles.size() >= _capacity) return false;
	if (isFixed() &&
		!contains(raylib::Vector2(particle.x + 0.5f, particle.y + 0.5f)))
		return false;
	if (resolve(particle.x, particle.y).cell != Cell::Free) return false;
	if (chunkAt(particle.x, particle.y, true) == nullptr) return false;
	++_layout;
	_particles.push_back(particle);
	_particles.back().body = 0;
	place(_particles.size() - 1, particle.x, particle.y);
	return true;
}

// Rebuilds the world from a file into this (empty) world: materials are
// matched by name, chunk sleep counters, the tick, parity and random state
// are put back, so a uniform-gravity world replays exactly as if it had
// never been saved. (N-body worlds re-evaluate their cached fields, so they
// match closely but not to the last bit.)
World::RestoreResult World::restore(const SavedWorld &saved) {
	PROFILE_ZONE("World::restore");
	RestoreResult result;
	// Bodies are found again from the loaded particles (their velocities
	// are absolute in the file).
	_bodies.clear();
	_members.clear();
	_bodyLoss.clear();
	_bodiesLabelled = false;
	std::vector<std::size_t> remap(saved.materials.size(), MaterialRegistry::npos);
	for (std::size_t i = 0; i < saved.materials.size(); ++i) {
		remap[i] = _materials.find(saved.materials[i]);
		if (remap[i] == MaterialRegistry::npos)
			result.missingMaterials.push_back(saved.materials[i]);
	}
	for (const SavedWorld::ChunkState &state : saved.chunks)
		if (Chunk *chunk = chunkAt(state.x << _shift, state.y << _shift, true))
			chunk->awake = state.awake;
	std::vector<std::size_t> source;
	source.reserve(saved.particles.size());
	for (std::size_t i = 0; i < saved.particles.size(); ++i) {
		Particle particle = saved.particles[i];
		if (particle.material >= remap.size() ||
			remap[particle.material] == MaterialRegistry::npos) {
			++result.unknownMaterial;
			continue;
		}
		particle.material = static_cast<std::uint16_t>(remap[particle.material]);
		if (!std::isfinite(particle.temperature) ||
			!(particle.offsetX >= 0.0f && particle.offsetX < 1.0f) ||
			!(particle.offsetY >= 0.0f && particle.offsetY < 1.0f) ||
			!insertRaw(particle)) {
			++result.dropped;
			continue;
		}
		source.push_back(i);
		++result.restored;
	}
	// place() woke the neighbours of every particle it put down; put the
	// saved sleep counters back.
	for (std::size_t k = 0; k < source.size() && k < _particles.size(); ++k)
		_particles[k].still = saved.particles[source[k]].still;
	for (const SavedWorld::ChunkState &state : saved.chunks)
		if (Chunk *chunk = findChunk(state.x, state.y)) {
			chunk->awake = state.awake;
			chunk->emptyTicks = state.emptyTicks;
			chunk->heat = state.heat;
			chunk->changed = false;
			chunk->active = false;
		}
	_tick = saved.tick;
	_parity = saved.parity;
	_random.setState(saved.random);
	_attractors = saved.attractors;
	redrawAll();
	return result;
}

// Undo: the first time a stroke touches a chunk, the chunk's particles are
// copied. Undo clears those chunks and puts the copies back. The simulation
// keeps running in between, so particles that fell out of a chunk since the
// stroke stay where they are.
World &World::recordChunk(std::int32_t chunkX, std::int32_t chunkY) {
	for (const ChunkSnapshot &snapshot : _stroke)
		if (snapshot.x == chunkX && snapshot.y == chunkY) return *this;
	ChunkSnapshot snapshot{chunkX, chunkY, {}};
	if (const Chunk *chunk = findChunk(chunkX, chunkY))
		for (std::int32_t cell : chunk->cells)
			if (cell >= 0)
				snapshot.particles.push_back(
					_particles[static_cast<std::size_t>(cell)]);
	_stroke.push_back(std::move(snapshot));
	return *this;
}

World &World::beginStroke() {
	_stroke.clear();
	_recording = true;
	return *this;
}

World &World::endStroke() {
	if (!_recording) return *this;
	_recording = false;
	if (_stroke.empty()) return *this;
	_undo.push_back(std::move(_stroke));
	_stroke.clear();
	std::size_t total = 0;
	for (const auto &stroke : _undo)
		for (const ChunkSnapshot &snapshot : stroke)
			total += snapshot.particles.size();
	while (_undo.size() > 1 &&
		   (_undo.size() > _maxUndo || total > _maxUndoParticles)) {
		for (const ChunkSnapshot &snapshot : _undo.front())
			total -= snapshot.particles.size();
		_undo.erase(_undo.begin());
	}
	return *this;
}

bool World::undo() {
	if (_recording) endStroke();
	if (_undo.empty()) return false;
	const std::vector<ChunkSnapshot> stroke = std::move(_undo.back());
	_undo.pop_back();
	for (const ChunkSnapshot &snapshot : stroke) {
		if (Chunk *chunk = findChunk(snapshot.x, snapshot.y)) {
			std::vector<std::size_t> indices;
			for (std::int32_t cell : chunk->cells)
				if (cell >= 0) indices.push_back(static_cast<std::size_t>(cell));
			std::sort(indices.rbegin(), indices.rend());
			for (std::size_t index : indices) remove(index);
			chunk->awake = _wakeTicks;
		}
		for (const Particle &particle : snapshot.particles) insertRaw(particle);
	}
	return true;
}

std::size_t World::getUndoDepth() const noexcept {
	return _undo.size();
}

bool World::track(std::int32_t x, std::int32_t y) {
	const Particle *particle = particleAt(x, y);
	_trackTemperature.clear();
	_trackSpeed.clear();
	if (particle == nullptr) {
		_tracked = npos;
		return false;
	}
	_tracked = static_cast<std::size_t>(particle - _particles.data());
	recordTracked();
	return true;
}

World &World::untrack() noexcept {
	_tracked = npos;
	return *this;
}

World &World::recordTracked() {
	if (_tracked >= _particles.size()) return *this;
	const Particle &particle = _particles[_tracked];
	if (_trackTemperature.size() >= _historyLength) {
		_trackTemperature.erase(_trackTemperature.begin());
		_trackSpeed.erase(_trackSpeed.begin());
	}
	_trackTemperature.push_back(particle.temperature);
	_trackSpeed.push_back(std::hypot(particle.velocityX, particle.velocityY));
	return *this;
}

const Particle *World::getTracked() const noexcept {
	return _tracked < _particles.size() ? &_particles[_tracked] : nullptr;
}

const std::vector<float> &World::getTrackedTemperature() const noexcept {
	return _trackTemperature;
}

const std::vector<float> &World::getTrackedSpeed() const noexcept {
	return _trackSpeed;
}
