#ifndef NOTIFICATIONS_HPP
#define NOTIFICATIONS_HPP

#include "Object.hpp"

#include <deque>
#include <string>
#include <string_view>

// Short messages stacked at the top of the screen that fade out on their own.
class Notifications : public Object {
  public:
	enum class Level { Info, Warning, Error };

  private:
	struct Note {
		std::string text;
		Level		level;
		double		expires;
	};

	std::deque<Note> _notes;

	static constexpr double		 _lifetime = 5.0;
	static constexpr double		 _fade = 0.5;
	static constexpr std::size_t _maxNotes = 6;
	static constexpr int		 _fontSize = 16;
	static constexpr float		 _padding = 8.0f;
	static constexpr float		 _top = 12.0f;

  public:
	Notifications() = default;
	Notifications(Notifications &&other) noexcept = default;
	Notifications(const Notifications &other) = delete;
	Notifications &operator=(Notifications &&other) noexcept = default;
	Notifications &operator=(const Notifications &other) = delete;
	~Notifications() noexcept override = default;

	Notifications		&push(Level level, const std::string &text);
	const Notifications &draw() const;
	Notifications		&prune();

	std::string_view className() const noexcept override;
};

#endif // NOTIFICATIONS_HPP
