#ifndef MATERIALREGISTRY_HPP
#define MATERIALREGISTRY_HPP

#include "Substance.hpp"
#include "Object.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The materials of a run, read from materials.json. A missing file is
// written out from the built-in defaults so there is always one to edit.
class MaterialRegistry : public Object {
  public:
	struct LoadResult {
		bool					 created = false;
		bool					 usedDefaults = false;
		std::vector<std::string> warnings;
	};

	static constexpr std::size_t npos = static_cast<std::size_t>(-1);

	// A material's "mix" map as read: other material's name, value 0..1.
	using MixMap = std::vector<std::pair<std::string, float>>;

  private:
	std::vector<std::unique_ptr<Substance>> _materials;
	// Pairwise `mix` (M10), size() x size(), 1 unless a material's "mix"
	// map says otherwise; symmetric.
	std::vector<float>						_mix;
	std::vector<MixMap>						_mixMaps;

	static bool parseInto(const std::string						&text,
						  std::vector<std::unique_ptr<Substance>> &materials,
						  std::vector<MixMap>					&mixMaps,
						  std::vector<std::string>				&warnings);
	void		buildMix(std::vector<std::string> &warnings);

  public:
	MaterialRegistry();
	MaterialRegistry(MaterialRegistry &&other) noexcept = default;
	MaterialRegistry(const MaterialRegistry &other) = delete;
	MaterialRegistry &operator=(MaterialRegistry &&other) noexcept = default;
	MaterialRegistry &operator=(const MaterialRegistry &other) = delete;
	~MaterialRegistry() noexcept override = default;

	LoadResult load(const std::string &path);
	LoadResult revert(const std::string &path);
	bool	   save(const std::string &path, std::string &error) const;

	const Substance &at(std::size_t index) const noexcept;
	Substance		&edit(std::size_t index) noexcept;
	std::size_t		size() const noexcept;
	std::size_t		find(std::string_view name) const noexcept;
	float			mix(std::size_t a, std::size_t b) const noexcept;
	// Sets the pair's mix on both sides (1 removes the exception).
	void			setMix(std::size_t a, std::size_t b, float value);

	static std::string_view defaults() noexcept;

	std::string_view className() const noexcept override;
};

#endif // MATERIALREGISTRY_HPP
