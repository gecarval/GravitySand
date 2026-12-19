#include "GLFunctions.hpp"

#include <cstring>

namespace gl {

#define GL_DEFINE_FUNCTION(type, name) type name = nullptr;
GL_FUNCTIONS(GL_DEFINE_FUNCTION)
#undef GL_DEFINE_FUNCTION

static constexpr GLint		 requiredMajor = 4;
static constexpr GLint		 requiredMinor = 3;
static constexpr const char *requiredExtensions[] = {
	"GL_ARB_compute_shader",
	"GL_ARB_shader_storage_buffer_object",
	"GL_ARB_shader_image_load_store",
	"GL_ARB_shading_language_420pack",
};

static bool nativeCompute = false;

static bool hasExtension(const char *name) noexcept {
	GLint count = 0;
	GetIntegerv(GL_NUM_EXTENSIONS, &count);
	for (GLint i = 0; i < count; ++i) {
		const char *extension = reinterpret_cast<const char *>(
			GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
		if (extension != nullptr && std::strcmp(extension, name) == 0)
			return true;
	}
	return false;
}

bool load(Loader loader, bool extensionsOnly) noexcept {
	if (loader == nullptr) return false;
	bool complete = true;
#define GL_LOAD_FUNCTION(type, name)                                           \
	name = reinterpret_cast<type>(loader("gl" #name));                         \
	complete = complete && name != nullptr;
	GL_FUNCTIONS(GL_LOAD_FUNCTION)
#undef GL_LOAD_FUNCTION
	if (!complete) return false;

	GLint major = 0;
	GLint minor = 0;
	GetIntegerv(GL_MAJOR_VERSION, &major);
	GetIntegerv(GL_MINOR_VERSION, &minor);
	nativeCompute = !extensionsOnly &&
					(major > requiredMajor ||
					 (major == requiredMajor && minor >= requiredMinor));
	if (nativeCompute) return true;
	for (const char *extension : requiredExtensions)
		if (!hasExtension(extension)) return false;
	return true;
}

const char *shaderHeader(GLenum stage) noexcept {
	if (nativeCompute) return "#version 430\n";
	if (stage == GL_COMPUTE_SHADER)
		return "#version 330\n"
			   "#extension GL_ARB_compute_shader : require\n"
			   "#extension GL_ARB_shader_storage_buffer_object : require\n"
			   "#extension GL_ARB_shader_image_load_store : require\n"
			   "#extension GL_ARB_shading_language_420pack : require\n";
	return "#version 330\n"
		   "#extension GL_ARB_shader_storage_buffer_object : require\n"
		   "#extension GL_ARB_shader_image_load_store : require\n"
		   "#extension GL_ARB_shading_language_420pack : require\n";
}

} // namespace gl
