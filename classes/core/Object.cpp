#include "Object.hpp"

std::atomic<std::uint64_t> Object::_counter{0};

Object::Object() noexcept : _id(nextId()) {
}

Object::~Object() = default;

Object::Object(const Object &) noexcept : _id(nextId()) {
}

Object::Object(Object &&) noexcept : _id(nextId()) {
}

Object &Object::operator=(const Object &) noexcept {
	return *this;
}

Object &Object::operator=(Object &&) noexcept {
	return *this;
}

std::uint64_t Object::id() const noexcept {
	return _id;
}

std::string_view Object::className() const noexcept {
	return "Object";
}

bool Object::equals(const Object &other) const noexcept {
	return this == &other;
}

std::size_t Object::hashCode() const noexcept {
	return std::hash<std::uint64_t>{}(_id);
}

std::string Object::toString() const {
	std::string s(className());
	s += '#';
	s += std::to_string(_id);
	return s;
}

// relaxed: only uniqueness matters, safe under OpenMP threads.
std::uint64_t Object::nextId() noexcept {
	return _counter.fetch_add(1, std::memory_order_relaxed);
}

bool Object::operator==(const Object &other) const noexcept {
	return equals(other);
}

std::ostream &operator<<(std::ostream &out, const Object &obj) {
	return out << obj.toString();
}
