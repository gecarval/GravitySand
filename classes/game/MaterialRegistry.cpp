#include "MaterialRegistry.hpp"

#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

using Json = nlohmann::json;

// Forces are accelerations in cells/s2, against a default uniform gravity
// of 50: liquids repel at 4x gravity and gases at 2x, so a cell holds up
// the column above it; liquid cohesion is a fraction of gravity, 0.1x for
// Water and 0.3x for the stickier Lava. Gases don't stick. Viscosity is
// the share of the velocity gap to the neighbours closed per tick: Water
// 0.05, Oil 0.2, Lava 0.6.

static constexpr const char *defaultMaterials = R"({
  "materials": [
    { "name": "Sand", "class": "solid", "color": "#C2B280", "shade": 0.1,
      "density": 1.6, "friction": 0.1, "conductivity": 0.15,
      "heatCapacity": 0.8 },
    { "name": "Stone", "class": "solid", "color": "#76767E", "shade": 0.1,
      "density": 2.5, "rigid": true, "conductivity": 0.3,
      "heatCapacity": 0.8 },
    { "name": "Glass", "class": "solid", "color": "#BCE4EE", "shade": 0.04,
      "density": 2.5, "rigid": true, "conductivity": 0.2,
      "heatCapacity": 0.8 },
    { "name": "Ice", "class": "solid", "color": "#A6D6F2", "shade": 0.05,
      "density": 0.92, "rigid": true, "temperature": -10,
      "conductivity": 0.4, "heatCapacity": 2 },
    { "name": "Snow", "class": "solid", "color": "#F2F6FF", "shade": 0.04,
      "density": 0.3, "friction": 0.5, "drag": 4, "drift": 0.3,
      "temperature": -5, "conductivity": 0.05, "heatCapacity": 2 },
    { "name": "Water", "class": "liquid", "color": "#2E6FD8", "shade": 0.05,
      "density": 1.0, "fluidity": 4, "conductivity": 0.3, "heatCapacity": 4,
      "repulsion": 200, "cohesion": 5, "range": 2, "viscosity": 0.05 },
    { "name": "Lava", "class": "liquid", "color": "#FF4A10", "shade": 0.12,
      "density": 2.6, "fluidity": 1, "friction": 0.6, "temperature": 1400,
      "conductivity": 0.2, "heatCapacity": 1.5, "repulsion": 200,
      "cohesion": 15, "range": 2, "viscosity": 0.6 },
    { "name": "Fire", "class": "gas", "color": "#FFD040", "colorEnd": "#B01800",
      "shade": 0.1, "density": 0.0003, "gravityScale": -0.6, "drag": 2,
      "drift": 0.4, "fluidity": 1, "life": [0.4, 1.2], "temperature": 800,
      "band": false, "conductivity": 0.1, "heatSource": true,
      "repulsion": 100, "cohesion": 0 },
    { "name": "Water vapour", "class": "gas", "color": "#C8D6E4",
      "shade": 0.05, "density": 0.0006, "gravityScale": -0.3, "drag": 3,
      "drift": 0.5, "fluidity": 2, "temperature": 110, "conductivity": 0.2,
      "repulsion": 100, "cohesion": 0 },
    { "name": "Cloud", "class": "gas", "color": "#E6EAF0", "shade": 0.04,
      "density": 0.0002, "gravityScale": -0.2, "drag": 4, "drift": 0.3,
      "fluidity": 2, "temperature": 0, "conductivity": 0.2,
      "repulsion": 100, "cohesion": 3 },
    { "name": "Oil", "class": "liquid", "color": "#7A4A0E", "shade": 0.06,
      "density": 0.85, "fluidity": 3, "conductivity": 0.15, "heatCapacity": 2,
      "repulsion": 200, "cohesion": 7, "range": 2, "viscosity": 0.2,
      "mix": { "Water": 0 } }
  ]
}
)";

MaterialRegistry::MaterialRegistry() {
	std::vector<std::string> ignored;
	parseInto(defaultMaterials, _materials, _mixMaps, ignored);
	buildMix(ignored);
}

std::string_view MaterialRegistry::defaults() noexcept {
	return defaultMaterials;
}

static bool readColor(const Json &value, raylib::Color &color) {
	if (!value.is_string()) return false;
	const std::string text = value.get<std::string>();
	if (text.size() != 7 && text.size() != 9) return false;
	if (text[0] != '#') return false;
	unsigned int r = 0, g = 0, b = 0, a = 255;
	const int	 read =
		text.size() == 7
			? std::sscanf(text.c_str(), "#%02x%02x%02x", &r, &g, &b)
			: std::sscanf(text.c_str(), "#%02x%02x%02x%02x", &r, &g, &b, &a);
	if (read != static_cast<int>(text.size() - 1) / 2) return false;
	color = raylib::Color(static_cast<unsigned char>(r),
						  static_cast<unsigned char>(g),
						  static_cast<unsigned char>(b),
						  static_cast<unsigned char>(a));
	return true;
}

namespace {

class Reader {
  private:
	const Json				 &_json;
	std::string				  _prefix;
	std::vector<std::string> &_warnings;

  public:
	Reader(const Json &json, const std::string &prefix,
		   std::vector<std::string> &warnings)
		: _json(json), _prefix(prefix), _warnings(warnings) {
	}

	void warn(const std::string &text) const {
		_warnings.push_back(_prefix + text);
	}

	void number(const char *key, float &field, float min, float max) const {
		if (!_json.contains(key)) return;
		const Json &value = _json.at(key);
		if (!value.is_number()) {
			warn(std::string(key) + ": expected a number, kept default");
			return;
		}
		const float raw = value.get<float>();
		field = std::isfinite(raw) ? std::clamp(raw, min, max) : field;
		if (field != raw)
			warn(std::string(key) + ": out of range, clamped");
	}

	void integer(const char *key, int &field, int min, int max) const {
		float value = static_cast<float>(field);
		number(key, value, static_cast<float>(min), static_cast<float>(max));
		field = static_cast<int>(std::lround(value));
	}

	void flag(const char *key, bool &field) const {
		if (!_json.contains(key)) return;
		if (_json.at(key).is_boolean())
			field = _json.at(key).get<bool>();
		else
			warn(std::string(key) + ": expected true or false, kept default");
	}

	void color(const char *key, raylib::Color &field) const {
		if (!_json.contains(key)) return;
		if (!readColor(_json.at(key), field))
			warn(std::string(key) + ": expected \"#RRGGBB\", kept default");
	}

	void life(float &min, float &max) const {
		if (!_json.contains("life")) return;
		const Json &value = _json.at("life");
		if (value.is_number() && value.get<float>() > 0.0f) {
			min = max = value.get<float>();
		} else if (value.is_array() && value.size() == 2 &&
				   value[0].is_number() && value[1].is_number() &&
				   value[0].get<float>() > 0.0f &&
				   value[1].get<float>() >= value[0].get<float>()) {
			min = value[0].get<float>();
			max = value[1].get<float>();
		} else {
			warn("life: expected seconds or [min, max], kept default");
		}
	}

	void mix(MaterialRegistry::MixMap &map) const {
		if (!_json.contains("mix")) return;
		const Json &value = _json.at("mix");
		if (!value.is_object()) {
			warn("mix: expected { \"Name\": 0..1 }, ignored");
			return;
		}
		for (const auto &[name, entry] : value.items()) {
			if (!entry.is_number()) {
				warn("mix: " + name + ": expected a number, ignored");
				continue;
			}
			const float raw = entry.get<float>();
			const float clamped =
				std::isfinite(raw) ? std::clamp(raw, 0.0f, 1.0f) : 1.0f;
			if (clamped != raw) warn("mix: " + name + ": out of range, clamped");
			map.emplace_back(name, clamped);
		}
	}
};

} // namespace

static const char *knownKeys[] = {
	"name",		 "class",		 "color", "colorEnd", "shade",
	"density",	 "gravityScale", "drag",  "restitution", "friction",
	"fluidity",	 "drift",		 "rigid", "life",	 "temperature",
	"band",		 "height",		 "conductivity", "heatCapacity",
	"heatSource", "repulsion",	 "cohesion",	 "range", "viscosity",
	"mix"};

static std::unique_ptr<Substance> readMaterial(const Json &json,
											  std::size_t index,
											  MaterialRegistry::MixMap &mix,
											  std::vector<std::string> &warnings) {
	const std::string where = "material " + std::to_string(index + 1) + ": ";
	if (!json.is_object() || !json.contains("name") ||
		!json.at("name").is_string() ||
		json.at("name").get<std::string>().empty()) {
		warnings.push_back(where + "needs a \"name\", skipped");
		return nullptr;
	}
	Substance::Properties properties;
	properties.name = json.at("name").get<std::string>();
	const Reader reader(json, properties.name + ": ", warnings);
	const std::string kind =
		json.contains("class") && json.at("class").is_string()
			? json.at("class").get<std::string>()
			: "";
	if (kind == "solid")
		properties.kind = Substance::Kind::Solid;
	else if (kind == "liquid")
		properties.kind = Substance::Kind::Liquid;
	else if (kind == "gas")
		properties.kind = Substance::Kind::Gas;
	else {
		reader.warn("\"class\" must be solid, liquid or gas, skipped");
		return nullptr;
	}
	if (properties.kind == Substance::Kind::Gas) properties.gravityScale = -0.3f;
	for (const auto &[key, value] : json.items())
		if (std::find(std::begin(knownKeys), std::end(knownKeys), key) ==
			std::end(knownKeys))
			reader.warn(key + ": unknown property, ignored");

	reader.color("color", properties.color);
	properties.colorEnd = properties.color;
	reader.color("colorEnd", properties.colorEnd);
	reader.number("shade", properties.shade, 0.0f, 1.0f);
	reader.number("density", properties.density, 0.0f, 100.0f);
	reader.number("gravityScale", properties.gravityScale, -10.0f, 10.0f);
	reader.number("drag", properties.drag, 0.0f, 100.0f);
	reader.number("restitution", properties.restitution, 0.0f, 1.0f);
	reader.number("friction", properties.friction, 0.0f, 1.0f);
	reader.integer("fluidity", properties.fluidity, 0, 32);
	reader.number("drift", properties.drift, 0.0f, 1.0f);
	reader.flag("rigid", properties.rigid);
	reader.life(properties.lifeMin, properties.lifeMax);
	reader.number("temperature", properties.temperature, -273.15f, 100000.0f);
	reader.flag("band", properties.band);
	reader.number("height", properties.height, -1.0f, 100000.0f);
	reader.number("conductivity", properties.conductivity, 0.0f, 1.0f);
	reader.number("heatCapacity", properties.heatCapacity, 0.05f, 100.0f);
	reader.flag("heatSource", properties.heatSource);
	reader.number("repulsion", properties.repulsion, 0.0f, 2000.0f);
	reader.number("cohesion", properties.cohesion, 0.0f, 500.0f);
	reader.number("range", properties.range, 1.0f, 4.0f);
	reader.number("viscosity", properties.viscosity, 0.0f, 1.0f);
	reader.mix(mix);

	switch (properties.kind) {
	case Substance::Kind::Solid:
		return std::make_unique<Solid>(properties);
	case Substance::Kind::Liquid:
		return std::make_unique<Liquid>(properties);
	case Substance::Kind::Gas:
		return std::make_unique<Gas>(properties);
	}
	return nullptr;
}

bool MaterialRegistry::parseInto(
	const std::string &text, std::vector<std::unique_ptr<Substance>> &result,
	std::vector<MixMap> &mixMaps, std::vector<std::string> &warnings) {
	Json json;
	try {
		json = Json::parse(text);
	} catch (const Json::parse_error &error) {
		warnings.push_back(std::string("not valid JSON: ") + error.what());
		return false;
	}
	if (!json.is_object() || !json.contains("materials") ||
		!json.at("materials").is_array()) {
		warnings.push_back("expected { \"materials\": [ ... ] }");
		return false;
	}
	std::vector<std::unique_ptr<Substance>> materials;
	std::vector<MixMap>						maps;
	const Json							  &list = json.at("materials");
	for (std::size_t i = 0; i < list.size(); ++i) {
		MixMap					   map;
		std::unique_ptr<Substance> material =
			readMaterial(list[i], i, map, warnings);
		if (!material) continue;
		const bool duplicate =
			std::any_of(materials.begin(), materials.end(),
						[&material](const std::unique_ptr<Substance> &other) {
							return other->getName() == material->getName();
						});
		if (duplicate) {
			warnings.push_back(material->getName() +
							   ": defined twice, the second one is skipped");
			continue;
		}
		if (materials.size() >= std::numeric_limits<std::uint16_t>::max()) {
			warnings.push_back("too many materials, the rest are skipped");
			break;
		}
		materials.push_back(std::move(material));
		maps.push_back(std::move(map));
	}
	if (materials.empty()) {
		warnings.push_back("no usable materials");
		return false;
	}
	result = std::move(materials);
	mixMaps = std::move(maps);
	return true;
}

// Each map applies both ways; when both sides name the pair, the smaller
// value wins.
void MaterialRegistry::buildMix(std::vector<std::string> &warnings) {
	const std::size_t n = _materials.size();
	_mix.assign(n * n, 1.0f);
	std::vector<bool> named(n * n, false);
	for (std::size_t a = 0; a < n && a < _mixMaps.size(); ++a) {
		const std::string &self = _materials[a]->getName();
		for (const auto &[name, value] : _mixMaps[a]) {
			const std::size_t b = find(name);
			if (b == npos) {
				warnings.push_back(self + ": mix: unknown material \"" + name +
								   "\", skipped");
				continue;
			}
			float mixed = value;
			if (named[a * n + b] && _mix[a * n + b] != value) {
				mixed = std::min(_mix[a * n + b], value);
				warnings.push_back(self + ": mix with " + name +
								   " disagrees with the other side, using the "
								   "smaller value");
			}
			_mix[a * n + b] = _mix[b * n + a] = mixed;
			named[a * n + b] = named[b * n + a] = true;
		}
	}
}

MaterialRegistry::LoadResult MaterialRegistry::load(const std::string &path) {
	LoadResult	  result;
	std::ifstream file(path);
	if (!file) {
		const std::filesystem::path target(path);
		std::error_code				code;
		if (target.has_parent_path())
			std::filesystem::create_directories(target.parent_path(), code);
		std::ofstream out(path);
		out << defaultMaterials;
		result.created = static_cast<bool>(out);
		if (!result.created)
			result.warnings.push_back("could not write " + path +
									  ", using built-in materials");
		return result;
	}
	std::stringstream buffer;
	buffer << file.rdbuf();
	if (!parseInto(buffer.str(), _materials, _mixMaps, result.warnings)) {
		result.usedDefaults = true;
		std::vector<std::string> ignored;
		parseInto(defaultMaterials, _materials, _mixMaps, ignored);
		buildMix(ignored);
	} else
		buildMix(result.warnings);
	return result;
}

// Takes the numbers back from the file for materials it already has.
// Adding, removing or reordering materials needs a restart, because the
// particles in the world refer to materials by position.
MaterialRegistry::LoadResult
MaterialRegistry::revert(const std::string &path) {
	LoadResult	  result;
	std::ifstream file(path);
	if (!file) {
		result.warnings.push_back("can't read " + path);
		return result;
	}
	std::stringstream buffer;
	buffer << file.rdbuf();
	std::vector<std::unique_ptr<Substance>> loaded;
	std::vector<MixMap>						maps;
	if (!parseInto(buffer.str(), loaded, maps, result.warnings)) return result;
	_mixMaps.resize(_materials.size());
	for (std::size_t i = 0; i < loaded.size(); ++i) {
		const std::unique_ptr<Substance> &fresh = loaded[i];
		const std::size_t				  index = find(fresh->getName());
		if (index == npos) {
			result.warnings.push_back(fresh->getName() +
									  ": new material, restart to use it");
			continue;
		}
		if (fresh->getKind() != _materials[index]->getKind()) {
			result.warnings.push_back(fresh->getName() +
									  ": class changed, restart to use it");
			continue;
		}
		_materials[index]->editProperties() = fresh->getProperties();
		_mixMaps[index] = std::move(maps[i]);
	}
	buildMix(result.warnings);
	return result;
}

static std::string hexColor(raylib::Color color) {
	char text[10];
	if (color.a == 255)
		std::snprintf(text, sizeof(text), "#%02X%02X%02X", color.r, color.g,
					  color.b);
	else
		std::snprintf(text, sizeof(text), "#%02X%02X%02X%02X", color.r,
					  color.g, color.b, color.a);
	return text;
}

static const char *kindKey(Substance::Kind kind) {
	switch (kind) {
	case Substance::Kind::Solid:
		return "solid";
	case Substance::Kind::Liquid:
		return "liquid";
	case Substance::Kind::Gas:
		return "gas";
	}
	return "solid";
}

static float rounded(float value) {
	return std::round(value * 1e5f) / 1e5f;
}

bool MaterialRegistry::save(const std::string &path, std::string &error) const {
	Json list = Json::array();
	for (std::size_t i = 0; i < _materials.size(); ++i) {
		const Substance::Properties &p = _materials[i]->getProperties();
		Json						 json = Json::object();
		json["name"] = p.name;
		json["class"] = kindKey(p.kind);
		json["color"] = hexColor(p.color);
		if (p.colorEnd != p.color) json["colorEnd"] = hexColor(p.colorEnd);
		json["shade"] = rounded(p.shade);
		json["density"] = rounded(p.density);
		json["gravityScale"] = rounded(p.gravityScale);
		json["drag"] = rounded(p.drag);
		json["restitution"] = rounded(p.restitution);
		json["friction"] = rounded(p.friction);
		json["fluidity"] = p.fluidity;
		json["drift"] = rounded(p.drift);
		json["rigid"] = p.rigid;
		if (p.lifeMax > 0.0f)
			json["life"] = Json::array({rounded(p.lifeMin), rounded(p.lifeMax)});
		json["temperature"] = rounded(p.temperature);
		if (p.kind == Substance::Kind::Gas) {
			json["band"] = p.band;
			json["height"] = rounded(p.height);
		}
		json["conductivity"] = rounded(p.conductivity);
		json["heatCapacity"] = rounded(p.heatCapacity);
		if (p.heatSource) json["heatSource"] = true;
		json["repulsion"] = rounded(p.repulsion);
		json["cohesion"] = rounded(p.cohesion);
		json["range"] = rounded(p.range);
		json["viscosity"] = rounded(p.viscosity);
		if (i < _mixMaps.size() && !_mixMaps[i].empty()) {
			Json mix = Json::object();
			for (const auto &[name, value] : _mixMaps[i])
				mix[name] = rounded(value);
			json["mix"] = mix;
		}
		list.push_back(json);
	}
	const std::string temporary = path + ".tmp";
	{
		std::ofstream out(temporary);
		out << Json{{"materials", list}}.dump(2) << '\n';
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

const Substance &MaterialRegistry::at(std::size_t index) const noexcept {
	return *_materials[index];
}

Substance &MaterialRegistry::edit(std::size_t index) noexcept {
	return *_materials[index];
}

std::size_t MaterialRegistry::size() const noexcept {
	return _materials.size();
}

std::size_t MaterialRegistry::find(std::string_view name) const noexcept {
	for (std::size_t i = 0; i < _materials.size(); ++i)
		if (_materials[i]->getName() == name) return i;
	return npos;
}

std::string_view MaterialRegistry::className() const noexcept {
	return "MaterialRegistry";
}

float MaterialRegistry::mix(std::size_t a, std::size_t b) const noexcept {
	const std::size_t n = _materials.size();
	if (a >= n || b >= n || _mix.size() != n * n) return 1.0f;
	return _mix[a * n + b];
}

void MaterialRegistry::setMix(std::size_t a, std::size_t b, float value) {
	const std::size_t n = _materials.size();
	if (a >= n || b >= n) return;
	_mixMaps.resize(n);
	value = std::clamp(value, 0.0f, 1.0f);
	const auto put = [&](std::size_t self, const std::string &other) {
		MixMap &map = _mixMaps[self];
		std::erase_if(map, [&](const auto &entry) { return entry.first == other; });
		if (value < 1.0f) map.emplace_back(other, value);
	};
	put(a, _materials[b]->getName());
	put(b, _materials[a]->getName());
	std::vector<std::string> ignored;
	buildMix(ignored);
}
