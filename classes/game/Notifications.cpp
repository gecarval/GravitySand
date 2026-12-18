#include "Notifications.hpp"

#include "Color.hpp"
#include "Rectangle.hpp"
#include "raylib.h"

#include <algorithm>

Notifications &Notifications::push(Level level, const std::string &text) {
	const int traceLevel = level == Level::Info		 ? LOG_INFO
						   : level == Level::Warning ? LOG_WARNING
													 : LOG_ERROR;
	TraceLog(traceLevel, "%s", text.c_str());
	_notes.push_back(Note{text, level, GetTime() + _lifetime});
	while (_notes.size() > _maxNotes) _notes.pop_front();
	return *this;
}

Notifications &Notifications::prune() {
	const double now = GetTime();
	while (!_notes.empty() && _notes.front().expires <= now) _notes.pop_front();
	return *this;
}

static raylib::Color accent(Notifications::Level level) {
	switch (level) {
	case Notifications::Level::Info:
		return raylib::Color(100, 120, 200, 255);
	case Notifications::Level::Warning:
		return raylib::Color(230, 170, 60, 255);
	case Notifications::Level::Error:
		return raylib::Color(220, 70, 70, 255);
	}
	return WHITE;
}

const Notifications &Notifications::draw() const {
	const double now = GetTime();
	float		 y = _top;
	for (const Note &note : _notes) {
		const float alpha = static_cast<float>(
			std::clamp((note.expires - now) / _fade, 0.0, 1.0));
		const int	width = MeasureText(note.text.c_str(), _fontSize);
		const float boxWidth = width + 2 * _padding + 4;
		const float boxHeight = _fontSize + 2 * _padding;
		const float x = (GetScreenWidth() - boxWidth) / 2;
		DrawRectangleRec(raylib::Rectangle(x, y, boxWidth, boxHeight),
						 Fade(raylib::Color(28, 28, 34, 235), alpha));
		DrawRectangleRec(raylib::Rectangle(x, y, 4, boxHeight),
						 Fade(accent(note.level), alpha));
		DrawText(note.text.c_str(), static_cast<int>(x + 4 + _padding),
				 static_cast<int>(y + _padding), _fontSize,
				 Fade(raylib::Color(230, 230, 235, 255), alpha));
		y += boxHeight + 4;
	}
	return *this;
}

std::string_view Notifications::className() const noexcept {
	return "Notifications";
}
