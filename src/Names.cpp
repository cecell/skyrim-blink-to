#include "Names.h"

namespace Names
{
	namespace
	{
		constexpr std::uint32_t kTamriel = 0x00003C;
		constexpr std::uint32_t kSolstheim = 0x000800;
		constexpr auto          kSkyrim = "Skyrim.esm"sv;
		constexpr auto          kDragonborn = "Dragonborn.esm"sv;

		// Vanilla numbers read with skqe from the map markers' fast travel targets (REFR): x, y, z and
		// rotation z in radians, unrounded. The game's live values are used when the reference exists.
		constexpr std::array kPlaces{
			DefaultPlace{ "Whiterun", Group::kCity, kSkyrim, 0, kTamriel, {}, 0 },
			DefaultPlace{ "Solitude", Group::kCity, kSkyrim, 0, kTamriel, {}, 0 },
			DefaultPlace{ "Windhelm", Group::kCity, kSkyrim, 0, kTamriel, {}, 0 },
			DefaultPlace{ "Riften", Group::kCity, kSkyrim, 0, kTamriel, {}, 0 },
			DefaultPlace{ "Markarth", Group::kCity, kSkyrim, 0, kTamriel, {}, 0 },
			DefaultPlace{ "Winterhold", Group::kTown, kSkyrim, 0x09F289, kTamriel, { 109883.578125f, 100639.078125f, -9032.0f }, 0.23120437562465668f },
			DefaultPlace{ "Dawnstar", Group::kTown, kSkyrim, 0x09F270, kTamriel, { 26331.66796875f, 101143.125f, -13251.349609375f }, 0.5977939963340759f },
			DefaultPlace{ "Falkreath", Group::kTown, kSkyrim, 0x0A6BEB, kTamriel, { -33978.32421875f, -89423.796875f, -3041.738525390625f }, 1.0000061988830566f },
			DefaultPlace{ "Morthal", Group::kTown, kSkyrim, 0x09F28A, kTamriel, { -36800.39453125f, 61761.80078125f, -13726.8203125f }, 5.614389896392822f },
			DefaultPlace{ "Riverwood", Group::kTown, kSkyrim, 0x01E614, kTamriel, { 19344.59765625f, -46707.44140625f, -132.74888610839844f }, 1.0000030994415283f },
			DefaultPlace{ "Rorikstead", Group::kTown, kSkyrim, 0x09F253, kTamriel, { -83443.4609375f, 6114.876953125f, -4484.75732421875f }, 5.766415119171143f },
			DefaultPlace{ "Ivarstead", Group::kTown, kSkyrim, 0x0A05CB, kTamriel, { 77653.2578125f, -66065.921875f, 10865.82421875f }, 5.566384315490723f },
			DefaultPlace{ "Dragon Bridge", Group::kTown, kSkyrim, 0x0A6BEA, kTamriel, { -100428.578125f, 85958.03125f, -11725.294921875f }, 3.6123926639556885f },
			DefaultPlace{ "Karthwasten", Group::kTown, kSkyrim, 0x09F26B, kTamriel, { -130486.2734375f, 39461.078125f, -6461.1611328125f }, 4.5663862228393555f },
			DefaultPlace{ "Shor's Stone", Group::kTown, kSkyrim, 0x0A05CC, kTamriel, { 163113.09375f, -62752.30078125f, 7487.85791015625f }, 0.15000773966312408f },
			DefaultPlace{ "Kynesgrove", Group::kTown, kSkyrim, 0x041025, kTamriel, { 133573.3125f, 11950.59765625f, -12511.0849609375f }, 2.7615926265716553f },
			DefaultPlace{ "Helgen", Group::kTown, kSkyrim, 0x05563F, kTamriel, { 22071.1015625f, -79056.6171875f, 8799.466796875f }, 4.41319465637207f },
			DefaultPlace{ "College of Winterhold", Group::kTown, kSkyrim, 0x09F28C, kTamriel, { 113296.28125f, 108555.078125f, -8119.3515625f }, 0.7415331602096558f },
			DefaultPlace{ "Raven Rock", Group::kTown, kDragonborn, Entry::kRavenRockMarker, kSolstheim, Entry::kRavenRockPosition, Entry::kRavenRockHeading },
			DefaultPlace{ "Skaal Village", Group::kTown, kDragonborn, 0x01DFBF, kSolstheim, { 74992.5546875f, 71843.171875f, 2650.251953125f }, 3.7000014781951904f },
			DefaultPlace{ "Tel Mithryn", Group::kTown, kDragonborn, 0x01D75F, kSolstheim, { 74856.25f, 24815.17578125f, 1761.44140625f }, 2.500002384185791f },
		};

		bool Skipped(unsigned char a_char)
		{
			return a_char == ' ' || a_char == '\t' || a_char == '-' || a_char == '_' || a_char == '\'';
		}
	}

	std::string Normalize(std::string_view a_text)
	{
		std::string out;
		for (std::size_t i = 0; i < a_text.size(); ++i) {
			const auto c = static_cast<unsigned char>(a_text[i]);
			// UTF-8 curly apostrophes (U+2018, U+2019).
			if (c == 0xE2 && i + 2 < a_text.size() && static_cast<unsigned char>(a_text[i + 1]) == 0x80 &&
				(static_cast<unsigned char>(a_text[i + 2]) == 0x98 || static_cast<unsigned char>(a_text[i + 2]) == 0x99)) {
				i += 2;
				continue;
			}
			if (c == '&') {
				out += "and";  // "Bee & Barb" and "Bee and Barb" are the same name
			} else if (!Skipped(c)) {
				out.push_back(static_cast<char>(std::tolower(c)));
			}
		}
		return out;
	}

	std::span<const DefaultPlace> Defaults()
	{
		return kPlaces;
	}

	const DefaultPlace* FindDefault(std::string_view a_text)
	{
		const auto wanted = Normalize(a_text);
		if (wanted.empty()) {
			return nullptr;
		}
		const auto it = std::ranges::find_if(kPlaces, [&](const DefaultPlace& a_place) { return Normalize(a_place.name) == wanted; });
		return it == kPlaces.end() ? nullptr : &*it;
	}

	const Entry::City* CityOf(const DefaultPlace& a_place)
	{
		return a_place.group == Group::kCity ? Entry::CityOfName(a_place.name) : nullptr;
	}

	std::optional<std::string> FindOverride(std::span<const std::string> a_savedNames, std::string_view a_text)
	{
		const auto wanted = Normalize(a_text);
		if (wanted.empty()) {
			return std::nullopt;
		}
		for (const auto& name : a_savedNames) {
			if (Normalize(name) == wanted) {
				return name;
			}
		}
		return std::nullopt;
	}

	std::vector<std::string> Overrides(std::span<const std::string> a_savedNames, const std::function<bool(const std::string&)>& a_isPlace)
	{
		std::vector<std::string> result;
		for (const auto& name : a_savedNames) {
			if (const auto key = Normalize(name); !key.empty() && a_isPlace(key)) {
				result.push_back(name);
			}
		}
		return result;
	}

	Target Decide(bool a_coordinates, const std::function<bool()>& a_override, const std::function<bool()>& a_defaultPlace,
		const std::function<bool()>& a_cell, const std::function<bool()>& a_marker, const std::function<bool()>& a_world)
	{
		return Decide(a_coordinates, a_override, a_defaultPlace, a_cell, a_marker, [] { return false; }, a_world);
	}

	Target Decide(bool a_coordinates, const std::function<bool()>& a_override, const std::function<bool()>& a_defaultPlace,
		const std::function<bool()>& a_cell, const std::function<bool()>& a_marker, const std::function<bool()>& a_person,
		const std::function<bool()>& a_world)
	{
		return Decide(a_coordinates, a_override, [] { return false; }, a_defaultPlace, a_cell, a_marker, [] { return false; }, a_person, a_world);
	}

	Target Decide(bool a_coordinates, const std::function<bool()>& a_override, const std::function<bool()>& a_saved, const std::function<bool()>& a_defaultPlace,
		const std::function<bool()>& a_cell, const std::function<bool()>& a_marker, const std::function<bool()>& a_interior, const std::function<bool()>& a_person,
		const std::function<bool()>& a_world)
	{
		if (a_coordinates) {
			return Target::kCoordinates;
		}
		if (a_override()) {
			return Target::kOverride;
		}
		if (a_saved()) {
			return Target::kSaved;
		}
		if (a_defaultPlace()) {
			return Target::kDefault;
		}
		if (a_cell()) {
			return Target::kCell;
		}
		if (a_marker()) {
			return Target::kMarker;
		}
		if (a_interior()) {
			return Target::kInterior;
		}
		if (a_person()) {
			return Target::kPerson;
		}
		return a_world() ? Target::kWorld : Target::kNothing;
	}

	ResetConfirm::Action ResetConfirm::OnCommand(bool a_isResetAll)
	{
		const bool wasArmed = _armed;
		_armed = false;
		if (!a_isResetAll) {
			return Action::kNone;
		}
		if (wasArmed) {
			return Action::kDo;
		}
		_armed = true;
		return Action::kList;
	}

	std::string SavedOverrideMessage(std::string_view a_name, bool a_replaced)
	{
		return std::format("jumpto: {} '{}' (used instead of the default; 'jumpto reset {}' brings the default back)", a_replaced ? "replaced" : "saved", a_name, a_name);
	}

	std::string UsingOwnMessage(std::string_view a_name)
	{
		return std::format("jumpto: using your own '{}'", a_name);
	}

	std::string BackToDefaultMessage(std::string_view a_name)
	{
		return std::format("jumpto: '{}' is back to the default", a_name);
	}

	std::string AlreadyDefaultMessage(std::string_view a_name)
	{
		return std::format("jumpto: '{}' already uses the default", a_name);
	}

	std::string NotAPlaceMessage(std::string_view a_name)
	{
		return std::format("jumpto: '{}' isn't a place name (jumpto places); jumpto deletejump is for other saved jumps", a_name);
	}

	std::string DefaultAgainMessage(std::string_view a_name)
	{
		return std::format("jumpto: the default '{}' is used again", a_name);
	}

	std::string PluginNotLoadedMessage(std::string_view a_place, std::string_view a_plugin)
	{
		return std::format("jumpto: {} is in {}, which isn't loaded", a_place, a_plugin);
	}
}
