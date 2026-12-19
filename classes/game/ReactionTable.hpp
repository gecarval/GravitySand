#ifndef REACTIONTABLE_HPP
#define REACTIONTABLE_HPP

#include "MaterialRegistry.hpp"
#include "Object.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// The reactions of a run, read from reactions.json and resolved against the
// materials by name. A missing file is written out from the built-in rules.
//
// - Threshold: `from` turns into `to` when its temperature is above or below
//   a value. Melting and freezing are two rules with different thresholds,
//   which gives the hysteresis that stops flip-flopping.
// - Contact: `from` touching `touching` turns into `to` (and the other one
//   into `otherTo`), with a chance per tick.
// - Emit: `from` releases `emit` into the free cell below it (along gravity)
//   and is used up, with a chance per tick. Clouds rain this way.
class ReactionTable : public Object {
  public:
	enum class Kind { Threshold, Contact, Emit };

	struct Reaction {
		Kind		kind = Kind::Threshold;
		std::string label;
		bool		enabled = true;
		std::size_t from = MaterialRegistry::npos;
		std::size_t to = MaterialRegistry::npos;
		std::size_t other = MaterialRegistry::npos;
		std::size_t otherTo = MaterialRegistry::npos;
		bool		hasThreshold = false;
		bool		above = true;
		float		threshold = 0.0f;
		float		chance = 1.0f;
		float		heat = 0.0f;
		float		otherHeat = 0.0f;
		int			neighbours = 0;
		float		minHeight = -1.0f;
	};

	struct LoadResult {
		bool					 created = false;
		bool					 usedDefaults = false;
		std::vector<std::string> warnings;
	};

  private:
	std::vector<Reaction>				  _reactions;
	std::vector<std::vector<std::size_t>> _byMaterial;
	std::size_t							  _materialCount;

	static bool parseInto(const std::string		 &text,
						  const MaterialRegistry &materials,
						  std::vector<Reaction>	 &reactions,
						  std::vector<std::string> &warnings);
	ReactionTable &index();

  public:
	explicit ReactionTable(const MaterialRegistry &materials);
	ReactionTable(ReactionTable &&other) noexcept = default;
	ReactionTable(const ReactionTable &other) = delete;
	ReactionTable &operator=(ReactionTable &&other) noexcept = default;
	ReactionTable &operator=(const ReactionTable &other) = delete;
	~ReactionTable() noexcept override = default;

	LoadResult load(const std::string &path, const MaterialRegistry &materials);
	bool	   save(const std::string &path, const MaterialRegistry &materials,
					std::string &error) const;
	bool	   parse(const std::string &text, const MaterialRegistry &materials,
					 std::vector<std::string> &warnings);

	const std::vector<std::size_t> &rulesFor(std::size_t material) const;
	const Reaction				   &at(std::size_t index) const noexcept;
	Reaction					   &edit(std::size_t index) noexcept;
	std::size_t						size() const noexcept;

	static std::string_view defaults() noexcept;

	std::string_view className() const noexcept override;
};

#endif // REACTIONTABLE_HPP
