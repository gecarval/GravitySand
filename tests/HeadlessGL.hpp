#ifndef HEADLESSGL_HPP
#define HEADLESSGL_HPP

// A GL 4.3 core context with no window or surface (EGL, Mesa's surfaceless
// platform), for running the compute path in tests and benchmarks.
#include "GLFunctions.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <cstdio>
#include <cstdlib>

class HeadlessGL {
  private:
	EGLDisplay _display = EGL_NO_DISPLAY;
	EGLContext _context = EGL_NO_CONTEXT;
	bool	   _ready = false;

  public:
	HeadlessGL() {
		const auto getPlatformDisplay =
			reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
				eglGetProcAddress("eglGetPlatformDisplayEXT"));
		if (getPlatformDisplay != nullptr)
			_display = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,
										  EGL_DEFAULT_DISPLAY, nullptr);
		if (_display == EGL_NO_DISPLAY) _display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
		if (_display == EGL_NO_DISPLAY || !eglInitialize(_display, nullptr, nullptr)) {
			std::printf("headless GL: no EGL display\n");
			return;
		}
		if (!eglBindAPI(EGL_OPENGL_API)) return;
		const EGLint configAttributes[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
										   EGL_NONE};
		EGLConfig config = nullptr;
		EGLint	  found = 0;
		eglChooseConfig(_display, configAttributes, &config, 1, &found);
		const EGLint contextAttributes[] = {
			EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 3,
			EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
			EGL_NONE};
		_context = eglCreateContext(_display, found > 0 ? config : EGL_NO_CONFIG_KHR,
									EGL_NO_CONTEXT, contextAttributes);
		if (_context == EGL_NO_CONTEXT ||
			!eglMakeCurrent(_display, EGL_NO_SURFACE, EGL_NO_SURFACE, _context)) {
			std::printf("headless GL: no GL 4.3 context (0x%x)\n", eglGetError());
			return;
		}
		// GPU_GLSL330=1: compile every shader as the game window does
		// (#version 330 + ARB extensions), not as 430.
		const char *legacy = std::getenv("GPU_GLSL330");
		_ready = gl::load(reinterpret_cast<gl::Loader>(eglGetProcAddress),
						  legacy != nullptr && legacy[0] == '1');
		if (!_ready) std::printf("headless GL: compute functions missing\n");
	}
	~HeadlessGL() {
		if (_display == EGL_NO_DISPLAY) return;
		eglMakeCurrent(_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
		if (_context != EGL_NO_CONTEXT) eglDestroyContext(_display, _context);
		eglTerminate(_display);
	}
	HeadlessGL(const HeadlessGL &) = delete;
	HeadlessGL &operator=(const HeadlessGL &) = delete;

	bool ready() const { return _ready; }
	const char *renderer() const {
		using GetString = const unsigned char *(*)(unsigned int);
		const auto get = reinterpret_cast<GetString>(eglGetProcAddress("glGetString"));
		return get ? reinterpret_cast<const char *>(get(0x1F01)) : "?";
	}
};

#endif // HEADLESSGL_HPP
