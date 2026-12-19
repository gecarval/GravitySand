#include "GpuHeat.hpp"

#include "GLFunctions.hpp"
#include "Profiler.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace {

constexpr float noSource = -1.0e30f;

// One thread per cell. Same harmonic-mean gather as the CPU pass.
constexpr const char *heatSource = R"(
layout(local_size_x = 256) in;

layout(std430, binding = 0) readonly buffer CellBuffer { int cells[]; };
layout(std430, binding = 1) readonly buffer EdgeBuffer { int edges[]; };
layout(std430, binding = 2) readonly buffer AmbientBuffer { float ambient[]; };
layout(std430, binding = 3) readonly buffer MaterialBuffer { uint material[]; };
layout(std430, binding = 4) readonly buffer TableBuffer { vec4 table[]; };
layout(std430, binding = 5) readonly buffer InBuffer { float before[]; };
layout(std430, binding = 6) writeonly buffer OutBuffer { float after[]; };

uniform uint  size;
uniform uint  cellCount;
uniform float rate;
uniform float h;
uniform float air;

float harmonic(float a, float b) { return a + b > 0.0 ? 2.0 * a * b / (a + b) : 0.0; }

void main() {
	uint id = gl_GlobalInvocationID.x;
	if (id >= cellCount) return;
	int code = cells[id];
	if (code < 0) return;
	int	 S = int(size);
	uint area = uint(S * S);
	uint chunk = id / area;
	int	 cell = int(id % area);
	int	 lx = cell % S;
	int	 ly = cell / S;
	int	 blocks = S / 4;
	float ambientHere = ambient[chunk * uint(blocks * blocks) +
								uint((ly / 4) * blocks + lx / 4)];
	uint i = uint(code);
	vec4 props = table[material[i]];
	if (props.z > -1.0e29) {
		after[i] = props.z;
		return;
	}
	float ti = before[i];
	float ki = props.x;
	float ci = props.y;
	float delta = 0.0;
	if (ki > 0.0) {
		const ivec2 sides[4] = ivec2[4](ivec2(1, 0), ivec2(0, 1), ivec2(-1, 0), ivec2(0, -1));
		for (int s = 0; s < 4; ++s) {
			int nx = lx + sides[s].x;
			int ny = ly + sides[s].y;
			int n;
			if (nx >= 0 && nx < S && ny >= 0 && ny < S)
				n = cells[chunk * area + uint(ny * S + nx)];
			else
				n = edges[(chunk * 4u + uint(s)) * uint(S) +
						  uint((s == 0 || s == 2) ? ly : lx)];
			if (n == -1) {
				if (air > 0.0)
					delta += rate * h * harmonic(ki, air) * (ambientHere - ti) / ci;
				continue;
			}
			if (n == -2) continue;
			uint j = uint(n >= 0 ? n : -(n + 10));
			float kj = table[material[j]].x;
			delta += rate * h * harmonic(ki, kj) * (before[j] - ti) / ci;
		}
	}
	float result = ti + delta;
	if (isnan(result) || isinf(result)) result = ambientHere;
	after[i] = clamp(result, -273.15, 100000.0);
}
)";

GLuint compile(std::string &error) {
	const GLuint shader = gl::CreateShader(GL_COMPUTE_SHADER);
	const char	*sources[] = {gl::shaderHeader(GL_COMPUTE_SHADER), heatSource};
	gl::ShaderSource(shader, 2, sources, nullptr);
	gl::CompileShader(shader);
	GLint ok = 0;
	gl::GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[1024] = {};
		gl::GetShaderInfoLog(shader, sizeof(log), nullptr, log);
		error = std::string("heat shader: ") + log;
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
		error = std::string("heat link: ") + log;
		gl::DeleteProgram(program);
		return 0;
	}
	return program;
}

} // namespace

GpuHeat::GpuHeat()
	: _program(0), _buffers{}, _capacity{}, _locations{}, _maxBlockBytes(0),
	  _lastMs(0.0f) {
	if (gl::CreateShader == nullptr) {
		_error = "no compute support";
		return;
	}
	_program = compile(_error);
	if (_program == 0) return;
	const char *names[] = {"size", "cellCount", "rate", "h", "air"};
	for (int i = 0; i < 5; ++i)
		_locations[i] = gl::GetUniformLocation(_program, names[i]);
	gl::GetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &_maxBlockBytes);
	if (_maxBlockBytes <= 0) _maxBlockBytes = std::numeric_limits<GLint>::max();
	gl::GenBuffers(Slots, _buffers);
}

GpuHeat::~GpuHeat() noexcept {
	if (gl::DeleteBuffers != nullptr && _buffers[0] != 0)
		gl::DeleteBuffers(Slots, _buffers);
	if (gl::DeleteProgram != nullptr && _program != 0)
		gl::DeleteProgram(_program);
}

bool GpuHeat::upload(int slot, const void *data, std::size_t bytes) {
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
	return true;
}

bool GpuHeat::diffuse(const Job &job, std::vector<float> &temperature,
					  std::string &reason) {
	PROFILE_ZONE("GpuHeat::diffuse");
	const auto start = std::chrono::steady_clock::now();
	if (_program == 0) {
		reason = _error.empty() ? "GPU not ready" : _error;
		return false;
	}
	std::vector<float> table;
	for (std::size_t m = 0; m < job.conductivity.size(); ++m) {
		table.push_back(job.conductivity[m]);
		table.push_back(job.capacity[m]);
		table.push_back(std::isnan(job.source[m]) ? noSource : job.source[m]);
		table.push_back(0.0f);
	}
	const std::size_t particles = job.temperature.size() * sizeof(float);
	const bool		  fits =
		upload(Cells, job.cells.data(), job.cells.size() * 4) &&
		upload(Edges, job.edges.data(), job.edges.size() * 4) &&
		upload(Ambient, job.ambient.data(), job.ambient.size() * 4) &&
		upload(Material, job.material.data(), job.material.size() * 4) &&
		upload(Table, table.data(), table.size() * 4) &&
		upload(TempA, job.temperature.data(), particles) &&
		upload(TempB, job.temperature.data(), particles);
	if (!fits) {
		reason = "buffers above the driver's SSBO limit";
		return false;
	}
	for (int slot = Cells; slot <= Table; ++slot)
		gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(slot),
						   _buffers[slot]);
	gl::UseProgram(_program);
	gl::Uniform1ui(_locations[1], static_cast<GLuint>(job.cells.size()));
	gl::Uniform1f(_locations[2], job.rate);
	gl::Uniform1f(_locations[3], job.h);
	gl::Uniform1f(_locations[4], job.air);
	const GLint size = job.size;
	gl::Uniform1ui(_locations[0], static_cast<GLuint>(size));
	const GLuint groups =
		static_cast<GLuint>((job.cells.size() + 255) / 256);
	int input = TempA;
	for (int substep = 0; substep < job.substeps; ++substep) {
		const int output = input == TempA ? TempB : TempA;
		gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, _buffers[input]);
		gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, _buffers[output]);
		if (groups > 0) gl::DispatchCompute(groups, 1, 1);
		gl::MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT |
						  GL_BUFFER_UPDATE_BARRIER_BIT);
		input = output;
	}
	gl::UseProgram(0);
	temperature.resize(job.temperature.size());
	if (!temperature.empty()) {
		gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, _buffers[input]);
		gl::GetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
							 static_cast<GLsizeiptr>(particles),
							 temperature.data());
	}
	gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
	_lastMs = std::chrono::duration<float, std::milli>(
				  std::chrono::steady_clock::now() - start)
				  .count();
	return true;
}

bool GpuHeat::isReady() const noexcept {
	return _program != 0;
}

const std::string &GpuHeat::getError() const noexcept {
	return _error;
}

float GpuHeat::getLastMs() const noexcept {
	return _lastMs;
}

std::string_view GpuHeat::className() const noexcept {
	return "GpuHeat";
}
