#include "Entry.h"

#include "Parse.h"

namespace Entry
{
	namespace
	{
		constexpr float kDegrees = Entry::kPi / 180.0f;

		constexpr std::array<City, 5> kCities{ {
			{ "Whiterun", 0x01A26F, { 0x01B1F1, 0 }, 1, { 19516.0f, -7428.0f, -3640.0f }, 90.0f, { 19244.0f, -7427.0f, -3595.0f } },
			{ "Solitude", 0x037EDF, { 0x01C386, 0x101D9E }, 2, { -65369.0f, 104581.0f, -8429.0f }, 66.0f, { -65903.0f, 104332.0f, -8441.0f } },
			{ "Windhelm", 0x01691D, { 0x055FCB, 0 }, 1, { 135010.0f, 35013.0f, -12451.0f }, 0.0f, { 135007.0f, 34642.0f, -12429.0f } },
			{ "Riften", 0x016BB4, { 0x042284, 0 }, 1, { 174305.0f, -92529.0f, 11115.0f }, 180.0f, { 174310.0f, -92036.0f, 11132.0f } },
			{ "Markarth", 0x016D71, { 0x01C389, 0 }, 1, { -173400.0f, 5408.0f, -3348.0f }, 266.0f, { -173158.0f, 5468.0f, -3349.0f } },
		} };

		bool EqualsNoCase(std::string_view a_lhs, std::string_view a_rhs)
		{
			return Parse::EqualsNoCase(a_lhs, a_rhs);
		}

		std::uint32_t Dword(const std::uint8_t* a_bytes)
		{
			std::uint32_t value;
			std::memcpy(&value, a_bytes, sizeof(value));
			return value;
		}
	}

	float Distance(const Vec3& a_lhs, const Vec3& a_rhs)
	{
		const auto dx = a_lhs.x - a_rhs.x;
		const auto dy = a_lhs.y - a_rhs.y;
		const auto dz = a_lhs.z - a_rhs.z;
		return std::sqrt(dx * dx + dy * dy + dz * dz);
	}

	std::int32_t GridOf(float a_coordinate)
	{
		return static_cast<std::int32_t>(std::floor(a_coordinate / kCellSize));
	}

	float WrapHeading(float a_radians)
	{
		constexpr float twoPi = kPi * 2.0f;
		auto            wrapped = std::fmod(a_radians, twoPi);
		if (wrapped < 0.0f) {
			wrapped += twoPi;
		}
		return wrapped;
	}

	float DegreesToHeading(float a_degrees)
	{
		return WrapHeading(a_degrees * kDegrees);
	}

	bool MatchesQueuePrologue(const std::uint8_t* a_code, std::size_t a_size)
	{
		// Each field is "mov rax/eax, [rdx+src]" then "mov [rcx+dst], rax/eax"; dst = base + src for all
		// of them. The three flag bytes follow, then ret.
		struct Step
		{
			bool         qword;
			std::uint8_t src;
		};
		constexpr std::array<Step, 12> steps{ { { true, 0x00 }, { true, 0x08 }, { false, 0x10 }, { false, 0x14 }, { false, 0x18 }, { false, 0x1C },
			{ false, 0x20 }, { false, 0x24 }, { true, 0x28 }, { true, 0x30 }, { false, 0x38 }, { false, 0x3C } } };
		constexpr std::array<std::uint8_t, 3> flagBytes{ 0x40, 0x42, 0x41 };

		std::size_t at = 0;
		std::int64_t base = -1;
		const auto  have = [&](std::size_t a_count) { return a_code && at + a_count <= a_size; };
		const auto  take = [&](std::initializer_list<std::uint8_t> a_bytes) {
            if (!have(a_bytes.size())) {
                return false;
            }
            for (const auto byte : a_bytes) {
                if (a_code[at++] != byte) {
                    return false;
                }
            }
            return true;
		};
		const auto store = [&](std::uint8_t a_src) {
			if (!have(4)) {
				return false;
			}
			const auto dst = static_cast<std::int64_t>(Dword(a_code + at));
			at += 4;
			if (base < 0) {
				base = dst - a_src;
			}
			return dst == base + a_src;
		};
		for (const auto& step : steps) {
			if (step.qword) {
				if (!(step.src == 0 ? take({ 0x48, 0x8B, 0x02 }) : take({ 0x48, 0x8B, 0x42, step.src })) || !take({ 0x48, 0x89, 0x81 }) || !store(step.src)) {
					return false;
				}
			} else if (!take({ 0x8B, 0x42, step.src }) || !take({ 0x89, 0x81 }) || !store(step.src)) {
				return false;
			}
		}
		if (base < 0x400 || base > 0x1000) {
			return false;  // the player's queued-move field is a few hundred bytes into the object
		}
		for (const auto src : flagBytes) {
			if (!take({ 0x0F, 0xB6, 0x42, src }) || !take({ 0x88, 0x81 }) || !store(src)) {
				return false;
			}
		}
		return take({ 0xC3 });
	}

	bool MatchesLoadCellPrologue(const std::uint8_t* a_code, std::size_t a_size)
	{
		constexpr std::array<std::uint8_t, 24> expected{ 0x4C, 0x8B, 0xDC, 0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x48,
			0x49, 0xC7, 0x43, 0xA0, 0xFE };
		return a_code && a_size >= expected.size() && std::equal(expected.begin(), expected.end(), a_code);
	}

	float QueueHeight(float a_defaultLandHeight)
	{
		return a_defaultLandHeight;
	}

	bool LandingDone(int a_groundedFrames, std::int64_t a_sincePlacedMs, std::int64_t a_limitMs)
	{
		return (a_groundedFrames >= 5 && a_sincePlacedMs >= 300) || a_sincePlacedMs >= a_limitMs;
	}

	bool LooksLikeOpenSea(bool a_onWater, std::size_t a_referenceCount)
	{
		return a_onWater && a_referenceCount == 0;
	}

	bool FellBelow(float a_playerZ, float a_spotZ)
	{
		return a_playerZ < a_spotZ - 400.0f;
	}

	bool IsSolstheim(std::string_view a_plugin, std::uint32_t a_localId)
	{
		return EqualsNoCase(a_plugin, "Dragonborn.esm") && a_localId == 0x000800;
	}

	Arrival TamrielEntrance(const std::optional<Vec3>& a_marker, float a_markerHeading)
	{
		const auto& whiterun = kCities[0];
		if (a_marker && Distance(*a_marker, whiterun.outside) <= kMarkerTolerance) {
			// The marker's own heading faces away from the city: turn around to face the gate.
			return { *a_marker, WrapHeading(a_markerHeading + kPi), true };
		}
		return { whiterun.outside, DegreesToHeading(90.0f), false };
	}

	std::span<const City> Cities()
	{
		return kCities;
	}

	const City* CityOfWorld(std::uint32_t a_localId)
	{
		const auto it = std::ranges::find(kCities, a_localId, &City::world);
		return it == kCities.end() ? nullptr : &*it;
	}

	const City* CityOfName(std::string_view a_name)
	{
		const auto it = std::ranges::find_if(kCities, [&](const City& a_city) { return EqualsNoCase(a_city.name, a_name); });
		return it == kCities.end() ? nullptr : &*it;
	}

	bool GateWorks(const Gate& a_gate, const Vec3& a_vanillaOutside)
	{
		if (!a_gate.exists || a_gate.deleted || a_gate.disabled || !a_gate.hasTeleport) {
			return false;
		}
		if (a_gate.linkResolved && !a_gate.linkedInCity) {
			return false;
		}
		const auto& outside = a_gate.outsideMarker ? *a_gate.outsideMarker : a_vanillaOutside;
		return Distance(a_gate.position, outside) <= kMarkerTolerance;
	}

	std::optional<std::size_t> WorkingGate(std::span<const Gate> a_gates, const Vec3& a_vanillaOutside)
	{
		for (std::size_t i = 0; i < a_gates.size(); ++i) {
			if (GateWorks(a_gates[i], a_vanillaOutside)) {
				return i;
			}
		}
		return std::nullopt;
	}

	bool IsOpenCity(std::span<const Gate> a_gates, const City& a_city)
	{
		return !WorkingGate(a_gates, a_city.outside).has_value();
	}

	Arrival InsideArrival(std::span<const Gate> a_gates, const City& a_city)
	{
		if (const auto working = WorkingGate(a_gates, a_city.outside); working && a_gates[*working].inside) {
			return { *a_gates[*working].inside, WrapHeading(a_gates[*working].insideHeading), true };
		}
		for (const auto& gate : a_gates) {
			if (gate.exists && !gate.deleted && !gate.disabled && gate.hasTeleport && gate.inside) {
				return { *gate.inside, WrapHeading(gate.insideHeading), true };
			}
		}
		return { a_city.inside, DegreesToHeading(a_city.insideHeadingDegrees), false };
	}

	std::string NoCellMessage(std::string_view a_world, std::int32_t a_x, std::int32_t a_y)
	{
		return std::format("jumpto: {} has no cell {},{}", a_world, a_x, a_y);
	}

	std::string WhichCellMessage(std::string_view a_world)
	{
		return std::format("jumpto: which cell of {}? Add X,Y, like jumpto 5,-11:{}", a_world, a_world);
	}

	std::string OpenCityMessage(std::string_view a_city)
	{
		return std::format("jumpto: {} is an open city in this game; going to its place in Tamriel", a_city);
	}
}
