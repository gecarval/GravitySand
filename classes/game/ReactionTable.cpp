#include "ReactionTable.hpp"

#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

using Json = nlohmann::json;

// Melting and freezing points sit apart (hysteresis), and the latent heat of
// each change never pushes the product back over its reverse threshold.
static constexpr const char *defaultReactions = R"({
  "reactions": [
    { "from": "Sand", "above": 1700, "to": "Glass", "heat": -50 },
    { "from": "Stone", "above": 1200, "to": "Lava", "heat": -100 },
    { "from": "Lava", "below": 900, "to": "Stone", "heat": 100 },
    { "from": "Water", "above": 100, "to": "Water vapour", "heat": -30 },
    { "from": "Water", "below": 0, "to": "Ice", "heat": 1 },
    { "from": "Ice", "above": 2, "to": "Water", "heat": -1 },
    { "from": "Snow", "above": 1, "to": "Water", "heat": -1 },
    { "from": "Water vapour", "below": 60, "to": "Cloud", "minHeight": 20,
      "neighbours": 3 },
    { "from": "Cloud", "above": 0, "emit": "Water", "chance": 0.0005 },
    { "from": "Cloud", "below": 0, "emit": "Snow", "chance": 0.0005 },
    { "from": "Lava", "touching": "Water", "to": "Stone",
      "otherTo": "Water vapour", "chance": 0.2, "heat": -600,
      "otherHeat": 100 },
    { "from": "Oil", "above": 300, "to": "Fire", "heat": 300 },
    { "from": "Oil", "touching": "Fire", "to": "Fire", "chance": 0.3,
      "heat": 600 }
  ]
}
)";

static constexpr float minTemperature = -273.15f;
static constexpr float maxTemperature = 100000.0f;

ReactionTable::ReactionTable(const MaterialRegistry &materials)
	: _materialCount(0) {
	std::vector<std::string> ignored;
	parse(defaultReactions, materials, ignored);
}

std::string_view ReactionTable::defaults() noexcept {
	return defaultReactions;
}

static const char *knownKeys[] = {
	"from",	  "to",		"touching", "otherTo",	  "emit",	   "above",
	"below",  "chance", "heat",		"otherHeat",  "neighbours", "minHeight",
	"enabled"};

static std::string makeLabel(const ReactionTable::Reaction &r,
							 const MaterialRegistry		   &materials) {
	const auto name = [&materials](std::size_t index) {
		return index < materials.size() ? materials.at(index).getName()
										: std::string("nothing");
	};
	std::string label = name(r.from);
	if (r.kind == ReactionTable::Kind::Contact)
		label += " + " + name(r.other);
	if (r.hasThreshold) label += r.above ? " (hot)" : " (cold)";
	if (r.kind == ReactionTable::Kind::Emit) return label + ": " + name(r.to);
	label += " -> " + name(r.to);
	if (r.kind == ReactionTable::Kind::Contact)
		label += " + " + name(r.otherTo);
	return label;
}

namespace {

struct RuleReader {
	const Json				 &json;
	const MaterialRegistry	 &materials;
	std::string				  where;
	std::vector<std::string> &warnings;

	void warn(const std::string &text) const {
		warnings.push_back(where + text);
	}

	bool material(const char *key, std::size_t &field, bool required) const {
		if (!json.contains(key)) {
			if (required) warn(std::string("needs \"") + key + "\", skipped");
			return !required;
		}
		const Json &value = json.at(key);
		if (!value.is_string()) {
			warn(std::string(key) + ": expected a material name, skipped");
			return false;
		}
		field = materials.find(value.get<std::string>());
		if (field == MaterialRegistry::npos) {
			warn(std::string(key) + ": no material called \"" +
				 value.get<std::string>() + "\", skipped");
			return false;
		}
		return true;
	}

	void number(const char *key, float &field, float min, float max) const {
		if (!json.contains(key)) return;
		const Json &value = json.at(key);
		if (!value.is_number() || !std::isfinite(value.get<float>())) {
			warn(std::string(key) + ": expected a number, kept default");
			return;
		}
		const float raw = value.get<float>();
		field = std::clamp(raw, min, max);
		if (field != raw) warn(std::string(key) + ": out of range, clamped");
	}
};

} // namespace

static bool readRule(const Json &json, std::size_t number,
					 const MaterialRegistry	  &materials,
					 ReactionTable::Reaction  &rule,
					 std::vector<std::string> &warnings) {
	const RuleReader reader{json, materials,
							"reaction " + std::to_string(number + 1) + ": ",
							warnings};
	if (!json.is_object()) {
		reader.warn("expected an object, skipped");
		return false;
	}
	for (const auto &[key, value] : json.items())
		if (std::find(std::begin(knownKeys), std::end(knownKeys), key) ==
			std::end(knownKeys))
			reader.warn(key + ": unknown key, ignored");
	if (!reader.material("from", rule.from, true)) return false;
	const bool contact = json.contains("touching");
	const bool emit = json.contains("emit");
	if (contact && emit) {
		reader.warn("can't be both \"touching\" and \"emit\", skipped");
		return false;
	}
	if (json.contains("above") && json.contains("below")) {
		reader.warn("has both \"above\" and \"below\", skipped");
		return false;
	}
	rule.hasThreshold = json.contains("above") || json.contains("below");
	rule.above = json.contains("above");
	reader.number(rule.above ? "above" : "below", rule.threshold,
				  minTemperature, maxTemperature);
	if (emit) {
		rule.kind = ReactionTable::Kind::Emit;
		if (!reader.material("emit", rule.to, true)) return false;
	} else {
		rule.kind = contact ? ReactionTable::Kind::Contact
							: ReactionTable::Kind::Threshold;
		if (!reader.material("to", rule.to, true)) return false;
	}
	if (contact && (!reader.material("touching", rule.other, true) ||
					!reader.material("otherTo", rule.otherTo, false)))
		return false;
	if (contact && rule.otherTo == MaterialRegistry::npos)
		rule.otherTo = rule.other;
	if (rule.kind == ReactionTable::Kind::Threshold && !rule.hasThreshold) {
		reader.warn("needs \"above\" or \"below\" (or \"touching\" / "
					"\"emit\"), skipped");
		return false;
	}
	reader.number("chance", rule.chance, 0.0f, 1.0f);
	reader.number("heat", rule.heat, -maxTemperature, maxTemperature);
	reader.number("otherHeat", rule.otherHeat, -maxTemperature,
				  maxTemperature);
	float neighbours = 0.0f;
	reader.number("neighbours", neighbours, 0.0f, 8.0f);
	rule.neighbours = static_cast<int>(std::lround(neighbours));
	reader.number("minHeight", rule.minHeight, -1.0f, maxTemperature);
	if (json.contains("enabled")) {
		if (json.at("enabled").is_boolean())
			rule.enabled = json.at("enabled").get<bool>();
		else
			reader.warn("enabled: expected true or false, kept default");
	}
	rule.label = makeLabel(rule, materials);
	return true;
}

static std::string formatNumber(float value) {
	char text[32];
	std::snprintf(text, sizeof(text), "%g", static_cast<double>(value));
	return text;
}

// A melt rule and its freeze rule must leave a gap, or a particle sitting at
// the threshold would change back and forth every tick.
static void checkHysteresis(const std::vector<ReactionTable::Reaction> &rules,
							const MaterialRegistry					 &materials,
							std::vector<std::string>				   &warnings) {
	using Kind = ReactionTable::Kind;
	for (const ReactionTable::Reaction &a : rules) {
		if (a.kind != Kind::Threshold || !a.above) continue;
		for (const ReactionTable::Reaction &b : rules) {
			if (b.kind != Kind::Threshold || b.above || b.from != a.to ||
				b.to != a.from)
				continue;
			const std::string pair = materials.at(a.from).getName() + " / " +
									 materials.at(a.to).getName();
			if (b.threshold >= a.threshold)
				warnings.push_back(pair + ": the change back (below " +
								   formatNumber(b.threshold) +
								   ") must be lower than the change (above " +
								   formatNumber(a.threshold) +
								   "), or it flip-flops");
			else if (a.threshold + a.heat <= b.threshold ||
					 b.threshold + b.heat >= a.threshold)
				warnings.push_back(pair + ": the latent heat pushes the "
										  "product back over its threshold");
		}
	}
}

bool ReactionTable::parseInto(const std::string		  &text,
							  const MaterialRegistry   &materials,
							  std::vector<Reaction>	   &result,
							  std::vector<std::string> &warnings) {
	Json json;
	try {
		json = Json::parse(text);
	} catch (const Json::parse_error &error) {
		warnings.push_back(std::string("not valid JSON: ") + error.what());
		return false;
	}
	if (!json.is_object() || !json.contains("reactions") ||
		!json.at("reactions").is_array()) {
		warnings.push_back("expected { \"reactions\": [ ... ] }");
		return false;
	}
	std::vector<Reaction> reactions;
	const Json			 &list = json.at("reactions");
	for (std::size_t i = 0; i < list.size(); ++i) {
		Reaction rule;
		if (readRule(list[i], i, materials, rule, warnings))
			reactions.push_back(rule);
	}
	checkHysteresis(reactions, materials, warnings);
	result = std::move(reactions);
	return true;
}

bool ReactionTable::parse(const std::string		 &text,
						  const MaterialRegistry &materials,
						  std::vector<std::string> &warnings) {
	if (!parseInto(text, materials, _reactions, warnings)) return false;
	_materialCount = materials.size();
	index();
	return true;
}

ReactionTable &ReactionTable::index() {
	_byMaterial.assign(_materialCount, {});
	for (std::size_t i = 0; i < _reactions.size(); ++i)
		if (_reactions[i].from < _materialCount)
			_byMaterial[_reactions[i].from].push_back(i);
	return *this;
}

ReactionTable::LoadResult ReactionTable::load(const std::string &path,
											  const MaterialRegistry &materials) {
	LoadResult	  result;
	std::ifstream file(path);
	if (!file) {
		parse(defaultReactions, materials, result.warnings);
		const std::filesystem::path target(path);
		std::error_code				code;
		if (target.has_parent_path())
			std::filesystem::create_directories(target.parent_path(), code);
		std::ofstream out(path);
		out << defaultReactions;
		result.created = static_cast<bool>(out);
		if (!result.created)
			result.warnings.push_back("could not write " + path +
									  ", using built-in reactions");
		return result;
	}
	std::stringstream buffer;
	buffer << file.rdbuf();
	if (!parse(buffer.str(), materials, result.warnings)) {
		result.usedDefaults = true;
		std::vector<std::string> ignored;
		parse(defaultReactions, materials, ignored);
	}
	return result;
}

static float rounded(float value) {
	return std::round(value * 1e5f) / 1e5f;
}

bool ReactionTable::save(const std::string &path,
						 const MaterialRegistry &materials,
						 std::string &error) const {
	const auto name = [&materials](std::size_t index) {
		return materials.at(index).getName();
	};
	Json list = Json::array();
	for (const Reaction &r : _reactions) {
		Json json = Json::object();
		json["from"] = name(r.from);
		if (r.kind == Kind::Contact) json["touching"] = name(r.other);
		if (r.hasThreshold)
			json[r.above ? "above" : "below"] = rounded(r.threshold);
		json[r.kind == Kind::Emit ? "emit" : "to"] = name(r.to);
		if (r.kind == Kind::Contact) json["otherTo"] = name(r.otherTo);
		if (r.chance != 1.0f) json["chance"] = rounded(r.chance);
		if (r.heat != 0.0f) json["heat"] = rounded(r.heat);
		if (r.otherHeat != 0.0f) json["otherHeat"] = rounded(r.otherHeat);
		if (r.neighbours > 0) json["neighbours"] = r.neighbours;
		if (r.minHeight >= 0.0f) json["minHeight"] = rounded(r.minHeight);
		if (!r.enabled) json["enabled"] = false;
		list.push_back(json);
	}
	const std::string temporary = path + ".tmp";
	{
		std::ofstream out(temporary);
		out << Json{{"reactions", list}}.dump(2) << '\n';
		if (!out) {
			error = "can't write " + temporary;
			return false;
		}
	}
	std::error_code code;
	std::filesystem::rename(temporary, path, code);
	if (code) error = code.message();
	return !code;
}

const std::vector<std::size_t> &
ReactionTable::rulesFor(std::size_t material) const {
	static const std::vector<std::size_t> none;
	return material < _byMaterial.size() ? _byMaterial[material] : none;
}

const ReactionTable::Reaction &
ReactionTable::at(std::size_t index) const noexcept {
	return _reactions[index];
}

ReactionTable::Reaction &ReactionTable::edit(std::size_t index) noexcept {
	return _reactions[index];
}

std::size_t ReactionTable::size() const noexcept {
	return _reactions.size();
}

std::string_view ReactionTable::className() const noexcept {
	return "ReactionTable";
}
