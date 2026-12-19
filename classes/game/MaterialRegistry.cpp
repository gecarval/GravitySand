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
      "density": 1.0, "fluidity": 4, "conductivity": 0.3, "heatCapacity": 4 },
    { "name": "Lava", "class": "liquid", "color": "#FF4A10", "shade": 0.12,
      "density": 2.6, "fluidity": 1, "friction": 0.6, "temperature": 1400,
      "conductivity": 0.2, "heatCapacity": 1.5 },
    { "name": "Fire", "class": "gas", "color": "#FFD040", "colorEnd": "#B01800",
      "shade": 0.1, "density": 0.0003, "gravityScale": -0.6, "drag": 2,
      "drift": 0.4, "fluidity": 1, "life": [0.4, 1.2], "temperature": 800,
      "band": false, "conductivity": 0.1, "heatSource": true },
    { "name": "Water vapour", "class": "gas", "color": "#C8D6E4",
      "shade": 0.05, "density": 0.0006, "gravityScale": -0.3, "drag": 3,
      "drift": 0.5, "fluidity": 2, "temperature": 110, "conductivity": 0.2 },
    { "name": "Cloud", "class": "gas", "color": "#E6EAF0", "shade": 0.04,
      "density": 0.0002, "gravityScale": -0.2, "drag": 4, "drift": 0.3,
      "fluidity": 2, "temperature": 0, "conductivity": 0.2 }
  ]
}
)";

MaterialRegistry::MaterialRegistry() {
	std::vector<std::string> ignored;
	parseInto(defaultMaterials, _materials, ignored);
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
};

} // namespace

static const char *knownKeys[] = {
	"name",		 "class",		 "color", "colorEnd", "shade",
	"density",	 "gravityScale", "drag",  "restitution", "friction",
	"fluidity",	 "drift",		 "rigid", "life",	 "temperature",
	"band",		 "height",		 "conductivity", "heatCapacity",
	"heatSource"};

static std::unique_ptr<Substance> readMaterial(const Json &json,
											  std::size_t index,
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
	std::vector<std::string> &warnings) {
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
	const Json							  &list = json.at("materials");
	for (std::size_t i = 0; i < list.size(); ++i) {
		std::unique_ptr<Substance> material = readMaterial(list[i], i, warnings);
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
	}
	if (materials.empty()) {
		warnings.push_back("no usable materials");
		return false;
	}
	result = std::move(materials);
	return true;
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
	if (!parseInto(buffer.str(), _materials, result.warnings)) {
		result.usedDefaults = true;
		std::vector<std::string> ignored;
		parseInto(defaultMaterials, _materials, ignored);
	}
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
	if (!parseInto(buffer.str(), loaded, result.warnings)) return result;
	for (const std::unique_ptr<Substance> &fresh : loaded) {
		const std::size_t index = find(fresh->getName());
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
	}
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
	for (const std::unique_ptr<Substance> &material : _materials) {
		const Substance::Properties &p = material->getProperties();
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
