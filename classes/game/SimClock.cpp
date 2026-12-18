#include "SimClock.hpp"

#include "raylib.h"

#include <algorithm>

SimClock::SimClock() noexcept
	: _accumulator(0.0), _tick(0), _paused(false), _pendingSteps(0),
	  _lastSteps(0), _behind(false), _simMs(0.0) {
}

SimClock &SimClock::advance(double frameTime, const Settings::Time &time,
							const Step &step) {
	const double dt = 1.0 / time.tickRate;
	const int	 maxSteps = static_cast<int>(time.maxStepsPerFrame);
	int			 steps = 0;
	if (_paused) {
		_accumulator = 0.0;
		steps = std::min(_pendingSteps, maxSteps);
	} else {
		_accumulator += std::clamp(frameTime, 0.0, _maxFrameTime) * time.speed;
		steps = static_cast<int>(_accumulator / dt);
		_behind = steps > maxSteps;
		steps = std::min(steps, maxSteps);
		_accumulator -= steps * dt;
		if (_behind) _accumulator = 0.0;
	}
	_pendingSteps = 0;

	const double start = GetTime();
	for (int i = 0; i < steps; ++i) {
		step(static_cast<float>(dt));
		++_tick;
	}
	const double elapsed = (GetTime() - start) * 1000.0;
	_simMs += (elapsed - _simMs) * _smoothing;
	_lastSteps = steps;
	return *this;
}

SimClock &SimClock::reset() noexcept {
	_accumulator = 0.0;
	_tick = 0;
	_pendingSteps = 0;
	_lastSteps = 0;
	_behind = false;
	_simMs = 0.0;
	return *this;
}

SimClock &SimClock::setPaused(bool paused) noexcept {
	_paused = paused;
	_behind = false;
	return *this;
}

// Stepping while running pauses first, so the step is actually visible.
SimClock &SimClock::requestStep() noexcept {
	if (!_paused) setPaused(true);
	++_pendingSteps;
	return *this;
}

bool SimClock::isPaused() const noexcept {
	return _paused;
}

bool SimClock::isBehind() const noexcept {
	return _behind;
}

std::uint64_t SimClock::getTick() const noexcept {
	return _tick;
}

int SimClock::getLastSteps() const noexcept {
	return _lastSteps;
}

double SimClock::getSimMs() const noexcept {
	return _simMs;
}

std::string_view SimClock::className() const noexcept {
	return "SimClock";
}
