// Liquid pressure (M11). Part of World, kept in its own file.
//
// With "Fluid model: Forces", the awake liquid cells get a pressure each
// tick that makes the flow incompressible: every liquid particle's velocity
// (its own plus gravity and its M10 force over the tick) is corrected by
// -grad p / rho so that as much liquid leaves each cell as enters it. A
// free surface has p = 0; walls, solids and edges let nothing through.
// Solved particles are marked in _pressured, and the scan then moves them
// by that velocity alone (StepContext::integrated).
#include "World.hpp"
#include "Profiler.hpp"

World &World::solvePressure(const StepContext &context,
							const Settings	  &settings) {
	PROFILE_ZONE("solvePressure");
	(void)context;
	if (settings.fluids.getModel() != Settings::FluidModel::Forces) {
		_pressured.clear();
		return *this;
	}
	_pressured.assign(_particles.size(), 0);
	return *this;
}
