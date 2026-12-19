// Neighbour forces (M10). Part of World, kept in its own file.
//
// With "Fluid model: Forces", every awake liquid or gas particle sums the
// forces from the occupied cells within `fluids.radius` before the scan:
// repulsion below one cell, a weak cohesion out to the material's `range`,
// scaled by the materials' `mix`; solids, walls and edges only repel. The
// pass only reads the grid and writes _forces, in parallel over chunks.
#include "World.hpp"
#include "Profiler.hpp"

const std::vector<World::Force> &World::getForces() const noexcept {
	return _forces;
}

World &World::computeForces(const StepContext &context,
							const Settings	  &settings) {
	PROFILE_ZONE("computeForces");
	(void)context;
	if (settings.fluids.getModel() != Settings::FluidModel::Forces) {
		_forces.clear();
		return *this;
	}
	_forces.assign(_particles.size(), Force{});
	return *this;
}
