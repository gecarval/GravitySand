#include "GpuGravity.hpp"

#include "GLFunctions.hpp"
#include "Profiler.hpp"

#include <algorithm>
#include <chrono>
#include <limits>

namespace {

enum Slot { Nodes, Points, Results, Attractors };

// Same walk and the same float formulas as GravityField::at(), so the two
// agree to rounding.
constexpr const char *computeSource = R"(
layout(local_size_x = 64) in;

struct Node {
	float centreX;
	float centreY;
	float halfSize;
	float mass;
	float massX;
	float massY;
	int	  child[4];
	int	  depth;
};

layout(std430, binding = 0) readonly buffer NodeBuffer { Node nodes[]; };
layout(std430, binding = 1) readonly buffer PointBuffer { vec2 points[]; };
layout(std430, binding = 2) writeonly buffer ResultBuffer { vec4 results[]; };
layout(std430, binding = 3) readonly buffer AttractorBuffer { vec4 attractors[]; };

uniform uint  count;
uniform uint  attractorCount;
uniform uint  nodeCount;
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
	for (uint i = 0u; i < attractorCount; ++i)
		sum += pull(attractors[i].xy - p, attractors[i].z);
	// Buffers only grow, so the counts come as uniforms, never .length().
	if (nodeCount > 0u) {
		int stack[64];
		int top = 0;
		stack[top++] = 0;
		while (top > 0) {
			Node node = nodes[stack[--top]];
			if (node.mass <= 0.0) continue;
			vec2  delta = vec2(node.massX, node.massY) - p;
			float distance2 = dot(delta, delta);
			bool  leaf = node.child[0] < 0 && node.child[1] < 0 &&
						node.child[2] < 0 && node.child[3] < 0;
			float reach = 2.0 * node.halfSize * inverseTheta +
						  length(vec2(node.massX - node.centreX,
									  node.massY - node.centreY));
			if (leaf || distance2 > reach * reach) {
				sum += pull(delta, node.mass);
				continue;
			}
			for (int c = 0; c < 4; ++c)
				if (node.child[c] >= 0 && top < 64) stack[top++] = node.child[c];
		}
	}
	results[index] = vec4(sum, 0.0);
}
)";

GLuint compile(std::string &error) {
	const GLuint shader = gl::CreateShader(GL_COMPUTE_SHADER);
	const char	*sources[] = {gl::shaderHeader(GL_COMPUTE_SHADER), computeSource};
	gl::ShaderSource(shader, 2, sources, nullptr);
	gl::CompileShader(shader);
	GLint ok = 0;
	gl::GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[1024] = {};
		gl::GetShaderInfoLog(shader, sizeof(log), nullptr, log);
		error = std::string("compute shader: ") + log;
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
		error = std::string("compute link: ") + log;
		gl::DeleteProgram(program);
		return 0;
	}
	return program;
}

} // namespace

GpuGravity::GpuGravity()
	: _program(0), _buffers{0, 0, 0, 0}, _capacity{0, 0, 0, 0}, _count(-1),
	  _attractorCount(-1), _nodeCount(-1), _g(-1), _inverseTheta(-1), _soft2(-1),
	  _maxBlockBytes(0), _lastMs(0.0f) {
	if (gl::CreateShader == nullptr) {
		_error = "no compute support";
		return;
	}
	_program = compile(_error);
	if (_program == 0) return;
	_count = gl::GetUniformLocation(_program, "count");
	_attractorCount = gl::GetUniformLocation(_program, "attractorCount");
	_nodeCount = gl::GetUniformLocation(_program, "nodeCount");
	_g = gl::GetUniformLocation(_program, "g");
	_inverseTheta = gl::GetUniformLocation(_program, "inverseTheta");
	_soft2 = gl::GetUniformLocation(_program, "soft2");
	gl::GetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &_maxBlockBytes);
	if (_maxBlockBytes <= 0) _maxBlockBytes = std::numeric_limits<GLint>::max();
	gl::GenBuffers(4, _buffers);
	_tree = std::make_unique<GpuTree>();
}

GpuGravity::~GpuGravity() noexcept {
	if (gl::DeleteBuffers != nullptr && _buffers[0] != 0)
		gl::DeleteBuffers(4, _buffers);
	if (gl::DeleteProgram != nullptr && _program != 0)
		gl::DeleteProgram(_program);
}

// Buffers only grow; an empty one still gets a few bytes so binding is valid.
bool GpuGravity::upload(int slot, const void *data, std::size_t bytes) {
	if (bytes > static_cast<std::size_t>(_maxBlockBytes)) return false;
	gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, _buffers[slot]);
	if (bytes > _capacity[slot] || _capacity[slot] == 0) {
		const std::size_t size = std::max<std::size_t>(bytes, 16);
		gl::BufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(size),
					   nullptr, GL_DYNAMIC_DRAW);
		_capacity[slot] = size;
	}
	if (bytes > 0 && data != nullptr)
		gl::BufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
						  static_cast<GLsizeiptr>(bytes), data);
	gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(slot),
					   _buffers[slot]);
	return true;
}

bool GpuGravity::evaluate(const GravityField &field,
						  const std::vector<Point> &points,
						  std::vector<GravityField::Sample> &samples,
						  std::string &reason) {
	PROFILE_ZONE("GpuGravity::evaluate");
	const auto start = std::chrono::steady_clock::now();
	if (_program == 0) {
		reason = _error.empty() ? "GPU not ready" : _error;
		return false;
	}
	const std::vector<GravityField::Node> &nodes = field.getNodes();
	std::vector<float>					   attractors;
	for (const GravityField::Mass &a : field.getAttractors()) {
		attractors.push_back(static_cast<float>(a.x - field.getOriginX()));
		attractors.push_back(static_cast<float>(a.y - field.getOriginY()));
		attractors.push_back(a.mass);
		attractors.push_back(0.0f);
	}
	const std::size_t nodeBytes = nodes.size() * sizeof(GravityField::Node);
	const std::size_t resultBytes = points.size() * 4 * sizeof(float);
	if (std::max({nodeBytes, resultBytes, points.size() * sizeof(Point)}) >
		static_cast<std::size_t>(_maxBlockBytes)) {
		reason = "buffers above the driver's SSBO limit (" +
				 std::to_string(_maxBlockBytes / 1024) + " KB)";
		return false;
	}
	upload(Nodes, nodes.data(), nodeBytes);
	upload(Points, points.data(), points.size() * sizeof(Point));
	upload(Results, nullptr, resultBytes);
	upload(Attractors, attractors.data(), attractors.size() * sizeof(float));
	const GravityField::Params &params = field.getParams();
	gl::UseProgram(_program);
	gl::Uniform1ui(_count, static_cast<GLuint>(points.size()));
	gl::Uniform1ui(_attractorCount,
				   static_cast<GLuint>(field.getAttractors().size()));
	gl::Uniform1ui(_nodeCount, static_cast<GLuint>(nodes.size()));
	gl::Uniform1f(_g, params.g);
	gl::Uniform1f(_inverseTheta, 1.0f / std::max(params.theta, 1e-3f));
	gl::Uniform1f(_soft2, params.softening * params.softening);
	const GLuint groups = static_cast<GLuint>(
		(points.size() + _groupSize - 1) / _groupSize);
	if (groups > 0) gl::DispatchCompute(groups, 1, 1);
	gl::MemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
	gl::UseProgram(0);
	std::vector<float> raw(points.size() * 4);
	if (!raw.empty()) {
		gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, _buffers[Results]);
		gl::GetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
							 static_cast<GLsizeiptr>(resultBytes), raw.data());
	}
	gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
	samples.resize(points.size());
	for (std::size_t i = 0; i < points.size(); ++i)
		samples[i] = GravityField::Sample{raw[i * 4], raw[i * 4 + 1],
										  raw[i * 4 + 2]};
	_lastMs = std::chrono::duration<float, std::milli>(
				  std::chrono::steady_clock::now() - start)
				  .count();
	return true;
}

bool GpuGravity::evaluateMasses(const std::vector<GravityField::Mass> &masses,
								const std::vector<GravityField::Mass> &attractors,
								const GravityField::Params &params,
								double originX, double originY,
								const std::vector<Point> &points,
								std::vector<GravityField::Sample> &samples,
								std::string &reason) {
	if (!_tree || !_tree->isReady()) {
		reason = _tree ? _tree->getError() : "GPU tree not ready";
		return false;
	}
	return _tree->evaluate(masses, attractors, params, originX, originY, points,
						   samples, reason);
}

bool GpuGravity::isReady() const noexcept {
	return _program != 0;
}

const std::string &GpuGravity::getError() const noexcept {
	return _error;
}

float GpuGravity::getLastMs() const noexcept {
	return _lastMs;
}

std::size_t GpuGravity::getMaxBlockBytes() const noexcept {
	return static_cast<std::size_t>(_maxBlockBytes);
}

// Lowers the buffer limit below the driver's, to test the fallback.
GpuGravity &GpuGravity::limitBlockBytes(std::size_t bytes) noexcept {
	_maxBlockBytes = static_cast<GLint>(
		std::min<std::size_t>(bytes, static_cast<std::size_t>(_maxBlockBytes)));
	if (_tree) _tree->limitBlockBytes(bytes);
	return *this;
}

std::string_view GpuGravity::className() const noexcept {
	return "GpuGravity";
}
