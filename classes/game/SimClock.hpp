#ifndef SIMCLOCK_HPP
#define SIMCLOCK_HPP

#include "Object.hpp"
#include "Settings.hpp"

#include <cstdint>
#include <functional>
#include <string_view>

// Fixed timestep: the simulation always advances in steps of 1 / tickRate,
// however fast frames are drawn. Steps per frame are capped, and when the cap
// is hit the leftover time is dropped so a slow frame can't snowball.
class SimClock : public Object {
  public:
	using Step = std::function<void(float dt)>;

  private:
	double		  _accumulator;
	std::uint64_t _tick;
	bool		  _paused;
	int			  _pendingSteps;
	int			  _lastSteps;
	bool		  _behind;
	double		  _simMs;

	static constexpr double _maxFrameTime = 0.25;
	static constexpr double _smoothing = 0.1;

  public:
	SimClock() noexcept;
	SimClock(SimClock &&other) noexcept = default;
	SimClock(const SimClock &other) = default;
	SimClock &operator=(SimClock &&other) noexcept = default;
	SimClock &operator=(const SimClock &other) = default;
	~SimClock() noexcept override = default;

	SimClock &advance(double frameTime, const Settings::Time &time,
					  const Step &step);
	SimClock &reset() noexcept;
	SimClock &setPaused(bool paused) noexcept;
	SimClock &requestStep() noexcept;

	bool		  isPaused() const noexcept;
	bool		  isBehind() const noexcept;
	std::uint64_t getTick() const noexcept;
	int			  getLastSteps() const noexcept;
	double		  getSimMs() const noexcept;

	std::string_view className() const noexcept override;
};

#endif // SIMCLOCK_HPP
