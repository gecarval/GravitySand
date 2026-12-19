#ifndef CHUNK_HPP
#define CHUNK_HPP

#include "raylib.h"

#include <cstdint>
#include <vector>

// A square block of cells. Each cell holds a particle index or -1. The chunk
// also keeps the pixels and texture it is drawn with.
struct Chunk {
	std::int32_t			  chunkX;
	std::int32_t			  chunkY;
	std::vector<std::int32_t> cells;
	std::vector<Color>		  pixels;
	// Gravity, per 4x4 block: mass and centre of mass (recomputed while the
	// chunk is awake, cached while it sleeps), non-gas count, and the field
	// sampled at the block centre.
	std::vector<float>		  blockMass;
	std::vector<float>		  blockX;
	std::vector<float>		  blockY;
	std::vector<std::uint16_t> blockSolid;
	std::vector<float>		  fieldX;
	std::vector<float>		  fieldY;
	std::vector<float>		  fieldPhi;
	std::uint64_t			  fieldTick;
	bool					  hasField;
	bool					  hasMass;
	Texture2D				  texture;
	std::int32_t			  count;
	int						  awake;
	int						  emptyTicks;
	int						  heat;
	bool					  changed;
	bool					  active;
	bool					  pixelsDirty;
	bool					  heatMark;

	Chunk(std::int32_t x, std::int32_t y, int size)
		: chunkX(x), chunkY(y),
		  cells(static_cast<std::size_t>(size) * size, -1), fieldTick(0),
		  hasField(false), hasMass(false), texture(),
		  count(0), awake(0), emptyTicks(0), heat(0), changed(false),
		  active(false), pixelsDirty(true), heatMark(false) {
	}
	Chunk(const Chunk &other) = delete;
	Chunk &operator=(const Chunk &other) = delete;
	~Chunk() {
		if (texture.id != 0) UnloadTexture(texture);
	}
};

#endif // CHUNK_HPP
