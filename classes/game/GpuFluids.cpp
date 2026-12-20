#include "GpuFluids.hpp"

#include "GLFunctions.hpp"
#include "Profiler.hpp"

#include <algorithm>
#include <chrono>
#include <limits>

namespace {

// One thread per cell of the packed chunks. The same loop, order and force
// law as World::computeForces(), so CPU and GPU agree up to rounding.
constexpr const char *forceSource = R"(
layout(local_size_x = 256) in;

layout(std430, binding = 0) readonly buffer CellBuffer { int cells[]; };
layout(std430, binding = 1) readonly buffer SelfBuffer { int selfs[]; };
layout(std430, binding = 2) readonly buffer OffsetBuffer { float offsets[]; };
layout(std430, binding = 3) readonly buffer VelocityBuffer { float velocities[]; };
layout(std430, binding = 4) readonly buffer MaterialBuffer { uint materialOf[]; };
layout(std430, binding = 5) readonly buffer MaterialTable { vec4 materialTable[]; };
layout(std430, binding = 6) readonly buffer PairTable { vec4 pairTable[]; };
layout(std430, binding = 7) writeonly buffer OutBuffer { float outForces[]; };

uniform uint  size;
uniform int   reach;
uniform uint  cellCount;
uniform uint  materials;
uniform float invDt;

void main() {
	uint id = gl_GlobalInvocationID.x;
	if (id >= cellCount) return;
	int s = selfs[id];
	if (s < 0) return;
	int	 S = int(size);
	uint area = uint(S * S);
	uint chunk = id / area;
	int	 cell = int(id % area);
	int	 lx = cell % S;
	int	 ly = cell / S;
	int	 P = S + 2 * reach;
	uint base = chunk * uint(P * P);
	uint a = materialOf[s];
	vec4 own = materialTable[a];
	float push = own.w;
	bool  liquid = own.y > 0.5 && invDt > 0.0;
	float mass = own.z;
	float sox = offsets[2 * s], soy = offsets[2 * s + 1];
	float svx = velocities[2 * s], svy = velocities[2 * s + 1];
	float fx = 0.0, fy = 0.0, gapX = 0.0, gapY = 0.0;
	for (int dy = -reach; dy <= reach; ++dy)
		for (int dx = -reach; dx <= reach; ++dx) {
			if (dx == 0 && dy == 0) continue;
			int code = cells[base + uint((ly + reach + dy) * P + lx + reach + dx)];
			if (code == -1) continue;
			bool  wall = code == -2;
			float rx = float(dx) - sox;
			float ry = float(dy) - soy;
			uint  b = 0u;
			vec4  pair = vec4(0.0);
			if (wall) {
				rx += 0.5;
				ry += 0.5;
			} else {
				rx += offsets[2 * code];
				ry += offsets[2 * code + 1];
				b = materialOf[code];
				vec4 other = materialTable[b];
				wall = other.x < 0.5;
				pair = pairTable[a * materials + b];
				if (liquid && other.y > 0.5) {
					float m = other.z;
					mass += m;
					gapX += m * pair.w * (velocities[2 * code] - svx);
					gapY += m * pair.w * (velocities[2 * code + 1] - svy);
				}
			}
			float r2 = rx * rx + ry * ry;
			if (r2 < 1e-12) continue;
			float scale = 0.0;
			if (wall) {
				if (r2 >= 1.0) continue;
				float r = sqrt(r2);
				scale = -push * (1.0 - r) / r;
			} else {
				float limit = max(1.0, pair.y);
				if (r2 >= limit * limit) continue;
				float r = sqrt(r2);
				if (r < 1.0)
					scale -= push * (1.0 - r);
				else if (pair.y > 1.0)
					scale += pair.x * (pair.y - r) / (pair.y - 1.0);
				if (pair.z > 0.0 && r < pair.y)
					scale -= pair.z * (1.0 - r / pair.y);
				scale /= r;
			}
			fx += scale * rx;
			fy += scale * ry;
		}
	if (liquid && mass > 0.0) {
		fx += gapX * invDt / mass;
		fy += gapY * invDt / mass;
	}
	outForces[2 * s] = fx;
	outForces[2 * s + 1] = fy;
}
)";

// One red-black half-sweep of the pressure system: the cells of one colour
// take (rhs + sum coef * p_neighbour) / diag, reading only the other
// colour, so the result is the same whatever order the GPU runs them in.
constexpr const char *pressureSource = R"(
layout(local_size_x = 256) in;

layout(std430, binding = 0) readonly buffer NeighbourBuffer { int neighbours[]; };
layout(std430, binding = 1) readonly buffer CoefBuffer { float coefs[]; };
layout(std430, binding = 2) readonly buffer DiagBuffer { float diags[]; };
layout(std430, binding = 3) readonly buffer RhsBuffer { float rhss[]; };
layout(std430, binding = 4) readonly buffer ColourBuffer { int colours[]; };
layout(std430, binding = 5) buffer PressureBuffer { float pressures[]; };

uniform uint cellCount;
uniform int  colour;

void main() {
	uint i = gl_GlobalInvocationID.x;
	if (i >= cellCount || colours[i] != colour) return;
	float sum = rhss[i];
	for (int k = 0; k < 4; ++k) {
		int n = neighbours[4u * i + uint(k)];
		if (n >= 0) sum += coefs[4u * i + uint(k)] * pressures[n];
	}
	float d = diags[i];
	if (d > 0.0) pressures[i] = sum / d;
}
)";

GLuint compile(const char *source, const char *name, std::string &error) {
	const GLuint shader = gl::CreateShader(GL_COMPUTE_SHADER);
	const char	*sources[] = {gl::shaderHeader(GL_COMPUTE_SHADER), source};
	gl::ShaderSource(shader, 2, sources, nullptr);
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

GpuFluids::GpuFluids()
	: _program(0), _buffers{}, _capacity{}, _pressureProgram(0),
	  _pressureBuffers{}, _pressureCapacity{}, _pressureLocations{},
	  _locations{}, _maxBlockBytes(0), _lastMs(0.0f) {
	if (gl::CreateShader == nullptr) {
		_error = "no compute support";
		return;
	}
	_program = compile(forceSource, "fluid force", _error);
	if (_program == 0) return;
	_pressureProgram = compile(pressureSource, "pressure", _error);
	if (_pressureProgram == 0) {
		gl::DeleteProgram(_program);
		_program = 0;
		return;
	}
	_pressureLocations[0] = gl::GetUniformLocation(_pressureProgram, "cellCount");
	_pressureLocations[1] = gl::GetUniformLocation(_pressureProgram, "colour");
	gl::GenBuffers(PressureSlots, _pressureBuffers);
	const char *names[] = {"size", "reach", "cellCount", "materials", "invDt"};
	for (int i = 0; i < 5; ++i)
		_locations[i] = gl::GetUniformLocation(_program, names[i]);
	gl::GetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &_maxBlockBytes);
	if (_maxBlockBytes <= 0) _maxBlockBytes = std::numeric_limits<GLint>::max();
	gl::GenBuffers(Slots, _buffers);
}

GpuFluids::~GpuFluids() noexcept {
	if (gl::DeleteBuffers != nullptr && _buffers[0] != 0)
		gl::DeleteBuffers(Slots, _buffers);
	if (gl::DeleteProgram != nullptr && _program != 0)
		gl::DeleteProgram(_program);
	if (gl::DeleteBuffers != nullptr && _pressureBuffers[0] != 0)
		gl::DeleteBuffers(PressureSlots, _pressureBuffers);
	if (gl::DeleteProgram != nullptr && _pressureProgram != 0)
		gl::DeleteProgram(_pressureProgram);
}

bool GpuFluids::upload(int slot, const void *data, std::size_t bytes) {
	return uploadTo(_buffers[slot], _capacity[slot], data, bytes);
}

bool GpuFluids::uploadTo(GLuint buffer, std::size_t &capacity, const void *data,
						 std::size_t bytes) {
	if (bytes > static_cast<std::size_t>(_maxBlockBytes)) return false;
	gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
	if (bytes > capacity || capacity == 0) {
		const std::size_t size = std::max<std::size_t>(bytes, 16);
		gl::BufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(size),
					   nullptr, GL_DYNAMIC_DRAW);
		capacity = size;
	}
	if (bytes > 0 && data != nullptr)
		gl::BufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
						  static_cast<GLsizeiptr>(bytes), data);
	return true;
}

bool GpuFluids::forces(const ForceJob &job, std::vector<float> &out,
					   std::string &reason) {
	PROFILE_ZONE("GpuFluids::forces");
	const auto start = std::chrono::steady_clock::now();
	if (_program == 0) {
		reason = _error.empty() ? "GPU not ready" : _error;
		return false;
	}
	const std::size_t outBytes = job.offset.size() * sizeof(float);
	const std::vector<float> zeros(job.offset.size(), 0.0f);
	const bool fits =
		upload(Cells, job.cells.data(), job.cells.size() * 4) &&
		upload(Self, job.self.data(), job.self.size() * 4) &&
		upload(Offset, job.offset.data(), job.offset.size() * 4) &&
		upload(Velocity, job.velocity.data(), job.velocity.size() * 4) &&
		upload(Material, job.material.data(), job.material.size() * 4) &&
		upload(MaterialTable, job.materialTable.data(), job.materialTable.size() * 4) &&
		upload(PairTable, job.pairTable.data(), job.pairTable.size() * 4) &&
		upload(Out, zeros.data(), outBytes);
	if (!fits) {
		reason = "buffers above the driver's SSBO limit";
		return false;
	}
	for (int slot = 0; slot < Slots; ++slot)
		gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(slot),
						   _buffers[slot]);
	gl::UseProgram(_program);
	gl::Uniform1ui(_locations[0], static_cast<GLuint>(job.size));
	gl::Uniform1i(_locations[1], job.reach);
	gl::Uniform1ui(_locations[2], static_cast<GLuint>(job.self.size()));
	gl::Uniform1ui(_locations[3], job.materials);
	gl::Uniform1f(_locations[4], job.invDt);
	const GLuint groups = static_cast<GLuint>((job.self.size() + 255) / 256);
	if (groups > 0) gl::DispatchCompute(groups, 1, 1);
	gl::MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
	gl::UseProgram(0);
	out.resize(job.offset.size());
	if (!out.empty()) {
		gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, _buffers[Out]);
		gl::GetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
							 static_cast<GLsizeiptr>(outBytes), out.data());
	}
	gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
	_lastMs = std::chrono::duration<float, std::milli>(
				  std::chrono::steady_clock::now() - start)
				  .count();
	return true;
}

bool GpuFluids::pressure(const PressureJob &job, std::vector<float> &p,
						 std::string &reason) {
	PROFILE_ZONE("GpuFluids::pressure");
	if (_pressureProgram == 0) {
		reason = _error.empty() ? "GPU not ready" : _error;
		return false;
	}
	const std::size_t count = job.diag.size();
	const auto		  put = [&](int slot, const void *data, std::size_t bytes) {
		 return uploadTo(_pressureBuffers[slot], _pressureCapacity[slot], data, bytes);
	};
	const bool same = job.neighbour == _lastNeighbour && job.coef == _lastCoef &&
					  job.diag == _lastDiag && job.colour == _lastColour;
	bool	   fits = true;
	if (!same) {
		fits = put(Neighbour, job.neighbour.data(), job.neighbour.size() * 4) &&
			   put(Coef, job.coef.data(), job.coef.size() * 4) &&
			   put(Diag, job.diag.data(), count * 4) &&
			   put(Colour, job.colour.data(), count * 4);
		if (fits) {
			_lastNeighbour = job.neighbour;
			_lastCoef = job.coef;
			_lastDiag = job.diag;
			_lastColour = job.colour;
		}
	}
	fits = fits && put(Rhs, job.rhs.data(), count * 4) &&
		   put(Pressure, job.p.data(), count * 4);
	if (!fits) {
		reason = "buffers above the driver's SSBO limit";
		return false;
	}
	for (int slot = 0; slot < PressureSlots; ++slot)
		gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(slot),
						   _pressureBuffers[slot]);
	gl::UseProgram(_pressureProgram);
	gl::Uniform1ui(_pressureLocations[0], static_cast<GLuint>(count));
	const GLuint groups = static_cast<GLuint>((count + 255) / 256);
	for (int iteration = 0; iteration < job.iterations && groups > 0; ++iteration)
		for (int colour = 0; colour < 2; ++colour) {
			gl::Uniform1i(_pressureLocations[1], colour);
			gl::DispatchCompute(groups, 1, 1);
			gl::MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
		}
	gl::MemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
	gl::UseProgram(0);
	p.resize(count);
	if (count > 0) {
		gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, _pressureBuffers[Pressure]);
		gl::GetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
							 static_cast<GLsizeiptr>(count * 4), p.data());
	}
	gl::BindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
	return true;
}

bool GpuFluids::isReady() const noexcept {
	return _program != 0;
}

const std::string &GpuFluids::getError() const noexcept {
	return _error;
}

float GpuFluids::getLastMs() const noexcept {
	return _lastMs;
}

std::string_view GpuFluids::className() const noexcept {
	return "GpuFluids";
}
