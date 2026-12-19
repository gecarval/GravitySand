#include "GpuTree.hpp"

#include "GLFunctions.hpp"
#include "Profiler.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace {

// Shared declarations: an internal node is body (centre of mass, mass),
// bounds (min, max) and links (left, right, parent). A child index below
// zero is the leaf -(index + 1), in sorted order.
constexpr const char *common = R"(
struct Node {
	vec4  body;
	vec4  bounds;
	ivec4 links;
};
)";

constexpr const char *mortonSource = R"(
layout(local_size_x = 256) in;
layout(std430, binding = 0) readonly buffer MassBuffer { vec4 masses[]; };
layout(std430, binding = 2) writeonly buffer KeyBuffer { uint keys[]; };
layout(std430, binding = 4) writeonly buffer ValueBuffer { uint values[]; };
uniform uint count;
uniform vec2 low;
uniform vec2 scale;
uint spread(uint v) {
	v &= 0xFFFFu;
	v = (v | (v << 8)) & 0x00FF00FFu;
	v = (v | (v << 4)) & 0x0F0F0F0Fu;
	v = (v | (v << 2)) & 0x33333333u;
	v = (v | (v << 1)) & 0x55555555u;
	return v;
}
void main() {
	uint i = gl_GlobalInvocationID.x;
	if (i >= count) return;
	vec2 q = clamp((masses[i].xy - low) * scale, vec2(0.0), vec2(65535.0));
	keys[i] = spread(uint(q.x)) | (spread(uint(q.y)) << 1);
	values[i] = i;
}
)";

constexpr const char *histogramSource = R"(
layout(local_size_x = 256) in;
layout(std430, binding = 1) readonly buffer KeyBuffer { uint keys[]; };
layout(std430, binding = 5) writeonly buffer CountBuffer { uint counts[]; };
uniform uint count;
uniform uint shift;
uniform uint blocks;
shared uint local[256];
void main() {
	uint t = gl_LocalInvocationID.x;
	local[t] = 0u;
	barrier();
	uint i = gl_WorkGroupID.x * 256u + t;
	if (i < count) atomicAdd(local[(keys[i] >> shift) & 255u], 1u);
	barrier();
	counts[t * blocks + gl_WorkGroupID.x] = local[t];
}
)";

// One workgroup: exclusive prefix sum over digit-major counts.
constexpr const char *scanSource = R"(
layout(local_size_x = 1024) in;
layout(std430, binding = 5) buffer CountBuffer { uint counts[]; };
uniform uint total;
shared uint sums[1024];
void main() {
	uint t = gl_LocalInvocationID.x;
	uint per = (total + 1023u) / 1024u;
	uint begin = min(t * per, total);
	uint end = min(begin + per, total);
	uint s = 0u;
	for (uint k = begin; k < end; ++k) s += counts[k];
	sums[t] = s;
	barrier();
	if (t == 0u) {
		uint run = 0u;
		for (uint k = 0u; k < 1024u; ++k) {
			uint v = sums[k];
			sums[k] = run;
			run += v;
		}
	}
	barrier();
	uint run = sums[t];
	for (uint k = begin; k < end; ++k) {
		uint v = counts[k];
		counts[k] = run;
		run += v;
	}
}
)";

// Stable scatter: the rank among same digits earlier in the block.
constexpr const char *scatterSource = R"(
layout(local_size_x = 256) in;
layout(std430, binding = 1) readonly buffer KeyIn { uint keysIn[]; };
layout(std430, binding = 2) writeonly buffer KeyOut { uint keysOut[]; };
layout(std430, binding = 3) readonly buffer ValueIn { uint valuesIn[]; };
layout(std430, binding = 4) writeonly buffer ValueOut { uint valuesOut[]; };
layout(std430, binding = 5) readonly buffer CountBuffer { uint counts[]; };
uniform uint count;
uniform uint shift;
uniform uint blocks;
shared uint digits[256];
void main() {
	uint t = gl_LocalInvocationID.x;
	uint i = gl_WorkGroupID.x * 256u + t;
	uint key = 0u;
	uint value = 0u;
	uint d = 256u;
	if (i < count) {
		key = keysIn[i];
		value = valuesIn[i];
		d = (key >> shift) & 255u;
	}
	digits[t] = d;
	barrier();
	if (i >= count) return;
	uint rank = 0u;
	for (uint j = 0u; j < t; ++j)
		if (digits[j] == d) ++rank;
	uint destination = counts[d * blocks + gl_WorkGroupID.x] + rank;
	keysOut[destination] = key;
	valuesOut[destination] = value;
}
)";

// Karras 2012: each internal node finds its key range and split.
constexpr const char *karrasSource = R"(
layout(local_size_x = 256) in;
layout(std430, binding = 1) readonly buffer KeyBuffer { uint keys[]; };
layout(std430, binding = 6) buffer NodeBuffer { Node nodes[]; };
layout(std430, binding = 7) writeonly buffer LeafParents { int leafParents[]; };
uniform uint count;
// Leading zeros by binary search: findMSB needs GLSL 4.00 (or
// ARB_gpu_shader5), and the window's 3.3 context compiles this as 330.
int clz(uint x) {
	if (x == 0u) return 32;
	int n = 0;
	if ((x & 0xFFFF0000u) == 0u) { n += 16; x <<= 16; }
	if ((x & 0xFF000000u) == 0u) { n += 8; x <<= 8; }
	if ((x & 0xF0000000u) == 0u) { n += 4; x <<= 4; }
	if ((x & 0xC0000000u) == 0u) { n += 2; x <<= 2; }
	if ((x & 0x80000000u) == 0u) { n += 1; }
	return n;
}
int delta(int i, int j) {
	if (j < 0 || j >= int(count)) return -1;
	uint a = keys[i];
	uint b = keys[j];
	if (a == b) return 32 + clz(uint(i ^ j));
	return clz(a ^ b);
}
void main() {
	int i = int(gl_GlobalInvocationID.x);
	if (i >= int(count) - 1) return;
	int d = (delta(i, i + 1) - delta(i, i - 1)) >= 0 ? 1 : -1;
	int minimum = delta(i, i - d);
	int most = 2;
	while (delta(i, i + most * d) > minimum) most *= 2;
	int l = 0;
	for (int t = most / 2; t >= 1; t /= 2)
		if (delta(i, i + (l + t) * d) > minimum) l += t;
	int j = i + l * d;
	int prefix = delta(i, j);
	int s = 0;
	for (int divisor = 2;; divisor *= 2) {
		int t = (l + divisor - 1) / divisor;
		if (delta(i, i + (s + t) * d) > prefix) s += t;
		if (t <= 1) break;
	}
	int gamma = i + s * d + min(d, 0);
	int left = min(i, j) == gamma ? -(gamma + 1) : gamma;
	int right = max(i, j) == gamma + 1 ? -(gamma + 2) : gamma + 1;
	nodes[i].links.x = left;
	nodes[i].links.y = right;
	if (left < 0) leafParents[gamma] = i; else nodes[gamma].links.z = i;
	if (right < 0) leafParents[gamma + 1] = i; else nodes[gamma + 1].links.z = i;
}
)";

// Bottom-up: the second child to arrive at a node fills it in.
constexpr const char *bottomUpSource = R"(
layout(local_size_x = 256) in;
layout(std430, binding = 0) readonly buffer MassBuffer { vec4 masses[]; };
layout(std430, binding = 3) readonly buffer ValueBuffer { uint values[]; };
layout(std430, binding = 6) coherent buffer NodeBuffer { Node nodes[]; };
layout(std430, binding = 7) readonly buffer LeafParents { int leafParents[]; };
layout(std430, binding = 8) coherent buffer FlagBuffer { uint flags[]; };
uniform uint count;
uniform float leafHalf;
void child(int c, out vec4 body, out vec4 bounds) {
	if (c < 0) {
		vec4 m = masses[values[-c - 1]];
		body = vec4(m.xy, m.z, 0.0);
		bounds = vec4(m.xy - leafHalf, m.xy + leafHalf);
	} else {
		body = nodes[c].body;
		bounds = nodes[c].bounds;
	}
}
void main() {
	uint i = gl_GlobalInvocationID.x;
	if (i >= count) return;
	int node = leafParents[i];
	while (true) {
		memoryBarrierBuffer();
		if (atomicAdd(flags[node], 1u) == 0u) return;
		vec4 b0, r0, b1, r1;
		child(nodes[node].links.x, b0, r0);
		child(nodes[node].links.y, b1, r1);
		float mass = b0.z + b1.z;
		vec2 centre = mass > 0.0 ? (b0.xy * b0.z + b1.xy * b1.z) / mass
								 : 0.5 * (b0.xy + b1.xy);
		nodes[node].body = vec4(centre, mass, 0.0);
		nodes[node].bounds = vec4(min(r0.xy, r1.xy), max(r0.zw, r1.zw));
		memoryBarrierBuffer();
		if (node == 0) return;
		node = nodes[node].links.z;
	}
}
)";

constexpr const char *walkSource = R"(
layout(local_size_x = 64) in;
layout(std430, binding = 0) readonly buffer MassBuffer { vec4 masses[]; };
layout(std430, binding = 3) readonly buffer ValueBuffer { uint values[]; };
layout(std430, binding = 6) readonly buffer NodeBuffer { Node nodes[]; };
layout(std430, binding = 9) readonly buffer PointBuffer { vec2 points[]; };
layout(std430, binding = 10) writeonly buffer ResultBuffer { vec4 results[]; };
layout(std430, binding = 11) readonly buffer AttractorBuffer { vec4 attractors[]; };
uniform uint  count;
uniform uint  leafCount;
uniform uint  attractorCount;
uniform float g;
uniform float inverseTheta;
uniform float soft2;
vec3 pull(vec2 delta, float mass) {
	float inverse = 1.0 / sqrt(dot(delta, delta) + soft2);
	float strength = g * mass * inverse * inverse * inverse;
	return vec3(strength * delta, -g * mass * inverse);
}
void main() {
	uint index = gl_GlobalInvocationID.x;
	if (index >= count) return;
	vec2 p = points[index];
	vec3 sum = vec3(0.0);
	for (uint a = 0u; a < attractorCount; ++a)
		sum += pull(attractors[a].xy - p, attractors[a].z);
	if (leafCount > 0u) {
		int stack[96];
		int top = 0;
		stack[top++] = leafCount == 1u ? -1 : 0;
		while (top > 0) {
			int c = stack[--top];
			if (c < 0) {
				vec4 m = masses[values[-c - 1]];
				sum += pull(m.xy - p, m.z);
				continue;
			}
			Node node = nodes[c];
			if (node.body.z <= 0.0) continue;
			vec2  delta = node.body.xy - p;
			float size = max(node.bounds.z - node.bounds.x, node.bounds.w - node.bounds.y);
			float reach = size * inverseTheta +
						  length(node.body.xy - 0.5 * (node.bounds.xy + node.bounds.zw));
			if (dot(delta, delta) > reach * reach) {
				sum += pull(delta, node.body.z);
				continue;
			}
			if (top < 95) {
				stack[top++] = node.links.x;
				stack[top++] = node.links.y;
			}
		}
	}
	results[index] = vec4(sum, 0.0);
}
)";

GLuint compile(const char *source, const char *name, std::string &error) {
	const GLuint shader = gl::CreateShader(GL_COMPUTE_SHADER);
	const char	*sources[] = {gl::shaderHeader(GL_COMPUTE_SHADER), common, source};
	gl::ShaderSource(shader, 3, sources, nullptr);
	gl::CompileShader(shader);
	GLint ok = 0;
	gl::GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[1024] = {};
		gl::GetShaderInfoLog(shader, sizeof(log), nullptr, log);
		error = std::string(name) + " shader: " + log;
		gl::DeleteShader(shader);
		return 0;
	}
	const GLuint program = gl::CreateProgram();
	gl::AttachShader(program, shader);
	gl::LinkProgram(program);
	gl::DeleteShader(shader);
	gl::GetProgramiv(program, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[1024] = {};
		gl::GetProgramInfoLog(program, sizeof(log), nullptr, log);
		error = std::string(name) + " link: " + log;
		gl::DeleteProgram(program);
		return 0;
	}
	return program;
}

} // namespace

GpuTree::GpuTree()
	: _programs{}, _buffers{}, _capacity{}, _maxBlockBytes(0), _lastMs(0.0f),
	  _lastMasses(0) {
	if (gl::CreateShader == nullptr) {
		_error = "no compute support";
		return;
	}
	const char *sources[Programs] = {mortonSource, histogramSource, scanSource,
									 scatterSource, karrasSource, bottomUpSource,
									 walkSource};
	const char *names[Programs] = {"morton", "histogram", "scan", "scatter",
								   "karras", "bottom-up", "walk"};
	for (int p = 0; p < Programs; ++p) {
		_programs[p] = compile(sources[p], names[p], _error);
		if (_programs[p] == 0) return;
	}
	gl::GetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &_maxBlockBytes);
	if (_maxBlockBytes <= 0) _maxBlockBytes = std::numeric_limits<GLint>::max();
	gl::GenBuffers(Slots, _buffers);
}

GpuTree::~GpuTree() noexcept {
	if (gl::DeleteBuffers != nullptr && _buffers[0] != 0)
		gl::DeleteBuffers(Slots, _buffers);
	if (gl::DeleteProgram != nullptr)
		for (GLuint program : _programs)
			if (program != 0) gl::DeleteProgram(program);
}

bool GpuTree::upload(int slot, const void *data, std::size_t bytes) {
	if (bytes > static_cast<std::size_t>(_maxBlockBytes)) return false;
	gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, _buffers[slot]);
	if (bytes > _capacity[slot] || _capacity[slot] == 0) {
		const std::size_t size = std::max<std::size_t>(bytes, 64);
		gl::BufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(size),
					   nullptr, GL_DYNAMIC_DRAW);
		_capacity[slot] = size;
	}
	if (bytes > 0 && data != nullptr)
		gl::BufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
						  static_cast<GLsizeiptr>(bytes), data);
	return true;
}

void GpuTree::bind(int slot, GLuint binding) {
	gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, _buffers[slot]);
}

GLint GpuTree::uniform(Program program, const char *name) const {
	return gl::GetUniformLocation(_programs[program], name);
}

void GpuTree::dispatch(Program program, std::size_t threads, unsigned group) {
	gl::UseProgram(_programs[program]);
	const GLuint groups = static_cast<GLuint>((threads + group - 1) / group);
	if (groups > 0) gl::DispatchCompute(groups, 1, 1);
	gl::MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
}

bool GpuTree::evaluate(const std::vector<GravityField::Mass> &masses,
					   const std::vector<GravityField::Mass> &attractors,
					   const GravityField::Params &params, double originX,
					   double originY,
					   const std::vector<FieldEvaluator::Point> &points,
					   std::vector<GravityField::Sample> &samples,
					   std::string &reason) {
	PROFILE_ZONE("GpuTree::evaluate");
	const auto start = std::chrono::steady_clock::now();
	if (_programs[Walk] == 0) {
		reason = _error.empty() ? "GPU tree not ready" : _error;
		return false;
	}
	const std::size_t count = masses.size();
	std::vector<float> packed;
	packed.reserve(count * 4);
	float lowX = 0.0f, lowY = 0.0f, highX = 0.0f, highY = 0.0f;
	for (std::size_t i = 0; i < count; ++i) {
		const float x = static_cast<float>(masses[i].x - originX);
		const float y = static_cast<float>(masses[i].y - originY);
		lowX = i == 0 ? x : std::min(lowX, x);
		lowY = i == 0 ? y : std::min(lowY, y);
		highX = i == 0 ? x : std::max(highX, x);
		highY = i == 0 ? y : std::max(highY, y);
		packed.insert(packed.end(), {x, y, masses[i].mass, 0.0f});
	}
	std::vector<float> pull;
	for (const GravityField::Mass &a : attractors)
		pull.insert(pull.end(), {static_cast<float>(a.x - originX),
								 static_cast<float>(a.y - originY), a.mass, 0.0f});
	const std::size_t blocks = (count + 255) / 256;
	const std::size_t internal = count > 1 ? count - 1 : 0;
	const std::vector<std::uint32_t> zeros(std::max<std::size_t>(internal, 1), 0);
	const bool fits =
		upload(Masses, packed.data(), packed.size() * 4) &&
		upload(KeysA, nullptr, count * 4) && upload(KeysB, nullptr, count * 4) &&
		upload(ValuesA, nullptr, count * 4) && upload(ValuesB, nullptr, count * 4) &&
		upload(Counts, nullptr, 256 * std::max<std::size_t>(blocks, 1) * 4) &&
		upload(Nodes, nullptr, std::max<std::size_t>(internal, 1) * 48) &&
		upload(LeafParents, nullptr, count * 4) &&
		upload(Flags, zeros.data(), zeros.size() * 4) &&
		upload(Points, points.data(), points.size() * sizeof(FieldEvaluator::Point)) &&
		upload(Results, nullptr, points.size() * 16) &&
		upload(Attractors, pull.data(), pull.size() * 4);
	if (!fits) {
		reason = "buffers above the driver's SSBO limit";
		return false;
	}
	if (count > 0) {
		bind(Masses, 0);
		bind(KeysA, 2);
		bind(ValuesA, 4);
		gl::UseProgram(_programs[Morton]);
		gl::Uniform1ui(uniform(Morton, "count"), static_cast<GLuint>(count));
		gl::Uniform2f(uniform(Morton, "low"), lowX, lowY);
		gl::Uniform2f(uniform(Morton, "scale"),
					  65535.0f / std::max(highX - lowX, 1e-3f),
					  65535.0f / std::max(highY - lowY, 1e-3f));
		dispatch(Morton, count, 256);
		// Four 8-bit passes, ping-pong; the sorted keys end up back in A.
		int keysIn = KeysA, keysOut = KeysB, valuesIn = ValuesA, valuesOut = ValuesB;
		for (int pass = 0; pass < 4; ++pass) {
			bind(keysIn, 1);
			bind(keysOut, 2);
			bind(valuesIn, 3);
			bind(valuesOut, 4);
			bind(Counts, 5);
			for (Program p : {Histogram, Scatter}) {
				gl::UseProgram(_programs[p]);
				gl::Uniform1ui(uniform(p, "count"), static_cast<GLuint>(count));
				gl::Uniform1ui(uniform(p, "shift"), static_cast<GLuint>(pass * 8));
				gl::Uniform1ui(uniform(p, "blocks"), static_cast<GLuint>(blocks));
			}
			gl::UseProgram(_programs[Scan]);
			gl::Uniform1ui(uniform(Scan, "total"), static_cast<GLuint>(256 * blocks));
			dispatch(Histogram, count, 256);
			dispatch(Scan, 1, 1);
			dispatch(Scatter, count, 256);
			std::swap(keysIn, keysOut);
			std::swap(valuesIn, valuesOut);
		}
		bind(KeysA, 1);
		bind(ValuesA, 3);
		bind(Nodes, 6);
		bind(LeafParents, 7);
		bind(Flags, 8);
		gl::UseProgram(_programs[Karras]);
		gl::Uniform1ui(uniform(Karras, "count"), static_cast<GLuint>(count));
		dispatch(Karras, internal, 256);
		if (internal > 0) {
			gl::UseProgram(_programs[BottomUp]);
			gl::Uniform1ui(uniform(BottomUp, "count"), static_cast<GLuint>(count));
			gl::Uniform1f(uniform(BottomUp, "leafHalf"), 2.0f);
			dispatch(BottomUp, count, 256);
		}
	}
	bind(Masses, 0);
	bind(ValuesA, 3);
	bind(Nodes, 6);
	bind(Points, 9);
	bind(Results, 10);
	bind(Attractors, 11);
	gl::UseProgram(_programs[Walk]);
	gl::Uniform1ui(uniform(Walk, "count"), static_cast<GLuint>(points.size()));
	gl::Uniform1ui(uniform(Walk, "leafCount"), static_cast<GLuint>(count));
	gl::Uniform1ui(uniform(Walk, "attractorCount"),
				   static_cast<GLuint>(attractors.size()));
	gl::Uniform1f(uniform(Walk, "g"), params.g);
	gl::Uniform1f(uniform(Walk, "inverseTheta"), 1.0f / std::max(params.theta, 1e-3f));
	gl::Uniform1f(uniform(Walk, "soft2"), params.softening * params.softening);
	dispatch(Walk, points.size(), 64);
	gl::UseProgram(0);
	std::vector<float> raw(points.size() * 4);
	if (!raw.empty()) {
		gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, _buffers[Results]);
		gl::GetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
							 static_cast<GLsizeiptr>(raw.size() * 4), raw.data());
	}
	gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
	samples.resize(points.size());
	for (std::size_t i = 0; i < points.size(); ++i)
		samples[i] = GravityField::Sample{raw[i * 4], raw[i * 4 + 1], raw[i * 4 + 2]};
	_lastMasses = count;
	_lastMs = std::chrono::duration<float, std::milli>(
				  std::chrono::steady_clock::now() - start)
				  .count();
	return true;
}

// The root of the last tree built, read back (for tests).
GpuTree::Root GpuTree::readRoot() {
	Root root;
	root.internalNodes = _lastMasses > 1 ? _lastMasses - 1 : 0;
	if (root.internalNodes == 0) return root;
	float body[4] = {};
	gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, _buffers[Nodes]);
	gl::GetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(body), body);
	gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
	root.x = body[0];
	root.y = body[1];
	root.mass = body[2];
	return root;
}

GpuTree &GpuTree::limitBlockBytes(std::size_t bytes) noexcept {
	_maxBlockBytes = static_cast<GLint>(
		std::min<std::size_t>(bytes, static_cast<std::size_t>(_maxBlockBytes)));
	return *this;
}

bool GpuTree::isReady() const noexcept {
	return _programs[Walk] != 0;
}

const std::string &GpuTree::getError() const noexcept {
	return _error;
}

float GpuTree::getLastMs() const noexcept {
	return _lastMs;
}

std::string_view GpuTree::className() const noexcept {
	return "GpuTree";
}
