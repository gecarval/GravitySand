#ifndef OBJECT_HPP
#define OBJECT_HPP

#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <ostream>
#include <string>
#include <string_view>

// Root of the class hierarchy, modelled on java.lang.Object.
// Per-instance cost: one vtable pointer + one 64-bit id (16 bytes on x86-64).
// No heap allocation, no per-instance strings.
//
// Subclasses customise behaviour by overriding:
//   className() -> constant name, e.g. `return "Button";`
//   equals()    -> value equality (default: identity, like Java)
//   hashCode()  -> must agree with equals()
//   toString()  -> human readable form
class Object {
  private:
	static std::atomic<std::uint64_t> _counter;
	std::uint64_t					  _id;

	static std::uint64_t nextId() noexcept;

  public:
	Object() noexcept;
	virtual ~Object();
	Object(const Object &other) noexcept;
	Object(Object &&other) noexcept;

	Object &operator=(const Object &other) noexcept;
	Object &operator=(Object &&other) noexcept;

	// C++20 synthesises operator!= from this.
	bool operator==(const Object &other) const noexcept;

	[[nodiscard]] std::uint64_t			   id() const noexcept;
	[[nodiscard]] virtual std::string_view className() const noexcept;
	[[nodiscard]] virtual bool equals(const Object &other) const noexcept;
	[[nodiscard]] virtual std::size_t hashCode() const noexcept;
	[[nodiscard]] virtual std::string toString() const;
};

std::ostream &operator<<(std::ostream &out, const Object &obj);

// Lets any Object be used as a key in std::unordered_map / unordered_set.
template <std::derived_from<Object> T> struct std::hash<T> {
	std::size_t operator()(const T &obj) const noexcept;
};

template <std::derived_from<Object> T>
std::size_t std::hash<T>::operator()(const T &obj) const noexcept {
	return obj.hashCode();
}

#endif
