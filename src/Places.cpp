#include "Places.h"

#include "Parse.h"

#include <fstream>

#include <nlohmann/json.hpp>

namespace Places
{
	namespace
	{
		std::string Lower(std::string_view a_text)
		{
			std::string out{ a_text };
			std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return out;
		}

		nlohmann::json ToJson(const FormRef& a_ref)
		{
			return { { "plugin", a_ref.plugin }, { "localId", std::format("{:06X}", a_ref.localId) }, { "editorId", a_ref.editorId } };
		}

		FormRef RefFromJson(const nlohmann::json& a_json)
		{
			FormRef ref;
			ref.plugin = a_json.value("plugin", "");
			ref.localId = Parse::FormId(a_json.value("localId", "")).value_or(0);
			ref.editorId = a_json.value("editorId", "");
			return ref;
		}

		nlohmann::json ToJson(const Place& a_place)
		{
			nlohmann::json json{
				{ "position", { a_place.x, a_place.y, a_place.z } },
				{ "heading", a_place.angleZ },
				{ "interior", a_place.interior },
				{ "cell", ToJson(a_place.cell) },
				{ "saved", a_place.saved },
			};
			if (!a_place.interior) {
				json["world"] = ToJson(a_place.world);
				json["cellXY"] = { a_place.cellX, a_place.cellY };
			}
			return json;
		}

		Place PlaceFromJson(const nlohmann::json& a_json)
		{
			Place place;
			const auto& pos = a_json.at("position");
			place.x = pos.at(0).get<float>();
			place.y = pos.at(1).get<float>();
			place.z = pos.at(2).get<float>();
			place.angleZ = a_json.value("heading", 0.0f);
			place.interior = a_json.value("interior", false);
			place.cell = RefFromJson(a_json.at("cell"));
			place.saved = a_json.value("saved", "");
			if (!place.interior) {
				place.world = RefFromJson(a_json.at("world"));
				place.cellX = a_json.at("cellXY").at(0).get<std::int32_t>();
				place.cellY = a_json.at("cellXY").at(1).get<std::int32_t>();
			}
			return place;
		}
	}

	bool Store::Load(const std::filesystem::path& a_file, std::string& a_error)
	{
		_file = a_file;
		_places.clear();
		_skipped.clear();
		_readable = true;
		std::error_code ec;
		if (!std::filesystem::exists(a_file, ec)) {
			return true;
		}
		try {
			std::ifstream in(a_file, std::ios::binary);
			const auto    json = nlohmann::json::parse(in);
			const auto&   jumps = json.at("jumps");
			if (!jumps.is_object()) {
				throw std::runtime_error("\"jumps\" isn't an object");
			}
			for (const auto& [name, entry] : jumps.items()) {
				try {
					_places.emplace_back(name, PlaceFromJson(entry));
				} catch (const std::exception& e) {
					_skipped.push_back({ name, entry, e.what() });
				}
			}
			return true;
		} catch (const std::exception& e) {
			_places.clear();
			_skipped.clear();
			_readable = false;
			a_error = std::format("{} couldn't be read ({}). It is left as it is. Jumps you save now last until you quit the game; fix or remove the file and restart to keep them", a_file.string(), e.what());
			return false;
		}
	}

	bool Store::Write(std::string& a_error) const
	{
		if (!_readable) {
			a_error = std::format("{} couldn't be read, so it isn't overwritten", _file.string());
			return false;
		}
		nlohmann::json jumps = nlohmann::json::object();
		for (const auto& skipped : _skipped) {
			jumps[skipped.name] = skipped.raw;  // a malformed entry, written back as it was read
		}
		for (const auto& [name, place] : _places) {
			jumps[name] = ToJson(place);
		}
		const nlohmann::json json{ { "version", 1 }, { "jumps", jumps } };
		std::error_code      ec;
		std::filesystem::create_directories(_file.parent_path(), ec);
		std::ofstream out(_file, std::ios::binary | std::ios::trunc);
		out << json.dump(2) << '\n';
		if (!out) {
			a_error = std::format("couldn't write {}", _file.string());
			return false;
		}
		return true;
	}

	bool Store::DropSkipped(const std::string& a_lowerName)
	{
		return std::erase_if(_skipped, [&](const Skipped& a_entry) { return Lower(a_entry.name) == a_lowerName; }) > 0;
	}

	std::vector<std::string> Store::Problems() const
	{
		std::vector<std::string> lines;
		for (const auto& skipped : _skipped) {
			lines.push_back(std::format("'{}': {}", skipped.name, skipped.why));
		}
		return lines;
	}

	bool Store::Set(std::string_view a_name, const Place& a_place)
	{
		const auto wanted = Lower(a_name);
		DropSkipped(wanted);  // saving under a damaged entry's name replaces it
		for (auto& [name, place] : _places) {
			if (Lower(name) == wanted) {
				name = a_name;
				place = a_place;
				return true;
			}
		}
		_places.emplace_back(a_name, a_place);
		return false;
	}

	std::optional<Place> Store::Get(std::string_view a_name) const
	{
		const auto wanted = Lower(a_name);
		for (const auto& [name, place] : _places) {
			if (Lower(name) == wanted) {
				return place;
			}
		}
		return std::nullopt;
	}

	std::optional<std::string> Store::NameOf(std::string_view a_name) const
	{
		const auto wanted = Lower(a_name);
		for (const auto& [name, place] : _places) {
			if (Lower(name) == wanted) {
				return name;
			}
		}
		return std::nullopt;
	}

	bool Store::Remove(std::string_view a_name)
	{
		const auto wanted = Lower(a_name);
		const bool dropped = DropSkipped(wanted);
		return std::erase_if(_places, [&](const auto& a_entry) { return Lower(a_entry.first) == wanted; }) > 0 || dropped;
	}

	std::vector<std::string> Store::Find(std::string_view a_search) const
	{
		const auto               needle = Lower(Parse::Trim(a_search));
		std::vector<std::string> names;
		for (const auto& [name, place] : _places) {
			if (needle.empty() || Lower(name).find(needle) != std::string::npos) {
				names.push_back(name);
			}
		}
		std::ranges::sort(names, {}, [](const std::string& a_name) { return Lower(a_name); });
		return names;
	}

	std::optional<std::string> ValidName(std::string_view a_text, std::string& a_error)
	{
		const auto name = Parse::Trim(a_text);
		if (name.empty()) {
			a_error = "needs a name";
			return std::nullopt;
		}
		if (name.size() > 64) {
			a_error = "the name is longer than 64 characters";
			return std::nullopt;
		}
		if (!std::ranges::all_of(name, [](unsigned char c) { return c >= 0x20 && c != 0x7F && c != ':'; })) {
			a_error = "a name can't contain ':' or control characters";
			return std::nullopt;
		}
		return std::string{ name };
	}
}
