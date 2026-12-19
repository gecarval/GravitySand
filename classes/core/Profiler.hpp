#ifndef PROFILER_HPP
#define PROFILER_HPP

// Tracy zones (https://github.com/wolfpld/tracy). `make PROFILE=1` fetches
// Tracy into lib/tracy and defines TRACY_ENABLE; otherwise the macros are
// empty and cost nothing. Connect with the Tracy profiler of the same
// version (see TRACY_TAG in the Makefile).
#ifdef TRACY_ENABLE
#include "tracy/Tracy.hpp"
#define PROFILE_ZONE(name) ZoneScopedN(name)
#define PROFILE_FRAME() FrameMark
#define PROFILE_PLOT(name, value) TracyPlot(name, value)
#else
#define PROFILE_ZONE(name)
#define PROFILE_FRAME()
#define PROFILE_PLOT(name, value)
#endif

#endif // PROFILER_HPP
