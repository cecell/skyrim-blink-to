#pragma once

// The game-free logic of how jumpto enters a worldspace: which spot a worldspace given without a
// cell means, whether a city is open, how a queued move is checked, and the texts. Nothing here
// touches the game, so the unit tests can run it. Jump.cpp reads the live game data into these.
namespace Entry
{
	constexpr float kCellSize = 4096.0f;
	constexpr float kPi = 3.14159265358979f;

	struct Vec3
	{
		float x{ 0 };
		float y{ 0 };
		float z{ 0 };
	};

	float Distance(const Vec3& a_lhs, const Vec3& a_rhs);

	// The grid cell a world coordinate is in (floor of v / 4096; -1 for -0.5).
	std::int32_t GridOf(float a_coordinate);

	// A heading in radians brought into 0 .. 2 pi.
	float WrapHeading(float a_radians);
	float DegreesToHeading(float a_degrees);

	// ---------- the game code that the direct move uses ----------

	// The start of the game's "store the player's queued move" function (AE ID 40442): it copies a
	// 0x48-byte PLAYER_TARGET_LOC field by field into the player, including the bytes at +0x40,
	// +0x42 and +0x41 (resetWeather, isValid, allowAutoSave). Same code on 1.6.1170 and 1.7.104 (only
	// the player offsets differ by 8).
	bool MatchesQueuePrologue(const std::uint8_t* a_code, std::size_t a_size);
	// The start of "get or load the exterior cell at this grid" (AE ID 20460).
	bool MatchesLoadCellPrologue(const std::uint8_t* a_code, std::size_t a_size);

	// ---------- the height a move is queued at ----------

	// Without a known ground height: the worldspace's default land height. It is at or below any
	// terrain, and the game raises a player queued below loaded terrain to the terrain + 32 (the
	// move's own ground check), so the player ends up standing on the ground, or on the sea floor.
	// A spot with no terrain keeps this height; jumpto then puts the player on the water instead.
	float QueueHeight(float a_defaultLandHeight);
	// For a known spot (back, Raven Rock, a gate): a little above it, so a floor is never above the feet.
	constexpr float kAboveSavedSpot = 8.0f;

	// ---------- the landing, and god mode ----------

	// True when the player has been safely down long enough, or the limit has passed.
	// a_groundedFrames: consecutive frames on the ground or swimming; a_sincePlaced and a_limit in ms.
	bool LandingDone(int a_groundedFrames, std::int64_t a_sincePlacedMs, std::int64_t a_limitMs);
	constexpr std::int64_t kLandLimitMs = 30000;     // a normal jump
	constexpr std::int64_t kFailedLandLimitMs = 3000;  // after a timeout: god mode isn't held longer than this

	// Placed on water in a cell with no references: open sea.
	bool LooksLikeOpenSea(bool a_onWater, std::size_t a_referenceCount);

	// A jump whose spot is known (back, Raven Rock, a gate) is moved back up if the player falls
	// this far below it while it loads (collision of objects not loaded yet).
	bool FellBelow(float a_playerZ, float a_spotZ);

	// ---------- the places a worldspace given alone means ----------

	// Solstheim: Dragonborn.esm 000800, and the fast travel marker of Raven Rock (REFR 019AC9).
	bool IsSolstheim(std::string_view a_plugin, std::uint32_t a_localId);
	constexpr std::uint32_t kRavenRockMarker = 0x019AC9;
	// The vanilla marker, used if the reference is missing.
	constexpr Vec3  kRavenRockPosition{ 31883.625f, 33411.352f, 386.140f };
	constexpr float kRavenRockHeading = 5.783195f;  // radians (331 degrees)

	// What a jump to a spot with a facing means.
	struct Arrival
	{
		Vec3  pos;
		float heading{ 0 };  // radians
		bool  live{ false };  // read from the game's data, not the vanilla numbers
	};

	// Tamriel alone: in front of Whiterun's gate, facing it. The marker is the outside arrival
	// marker of the city-side door (Skyrim.esm 01B1F3); its own heading faces away from the city.
	constexpr std::uint32_t kWhiterunCityDoor = 0x01B1F3;
	constexpr float         kMarkerTolerance = 1000.0f;
	// a_marker: the door's teleport position and rotation z, if the door, its link and its data exist.
	Arrival TamrielEntrance(const std::optional<Vec3>& a_marker, float a_markerHeading);

	// The five cities with their own worldspace (Skyrim.esm), their gate doors in Tamriel, and the
	// vanilla numbers: where the gate's teleport data puts you inside the city, and the outside
	// arrival marker (the position of the city-side door's data, back in Tamriel).
	struct City
	{
		std::string_view           name;
		std::uint32_t              world;
		std::array<std::uint32_t, 2> gates;
		std::size_t                gateCount;
		Vec3                       inside;
		float                      insideHeadingDegrees;
		Vec3                       outside;
	};
	std::span<const City> Cities();
	const City*           CityOfWorld(std::uint32_t a_localId);
	const City*           CityOfName(std::string_view a_name);  // for the tests and the log

	// One gate door as the game has it right now.
	struct Gate
	{
		bool                exists{ false };
		bool                deleted{ false };
		bool                disabled{ false };
		bool                hasTeleport{ false };      // it has teleport data pointing at a door
		bool                linkResolved{ false };     // that door is in memory
		bool                linkedInCity{ false };     // ... and stands in the city's worldspace (only if linkResolved)
		Vec3                position;                  // the gate's own position in Tamriel
		std::optional<Vec3> outsideMarker;             // the linked door's own teleport position, if it resolved
		std::optional<Vec3> inside;                    // this gate's teleport position (where it takes you)
		float               insideHeading{ 0 };        // its rotation z, radians
	};

	// A gate works only if it exists, isn't deleted or disabled, has teleport data whose linked door
	// stands in the city's worldspace (an unresolved link is given the benefit of the doubt), and is
	// within 1000 units of the outside arrival marker (the live one, else the vanilla one).
	bool GateWorks(const Gate& a_gate, const Vec3& a_vanillaOutside);
	// The first gate that works; none: the city is open (Open Cities Skyrim drops the gate's teleport
	// data; Exterior Cities moves the gate underground).
	std::optional<std::size_t> WorkingGate(std::span<const Gate> a_gates, const Vec3& a_vanillaOutside);
	bool                       IsOpenCity(std::span<const Gate> a_gates, const City& a_city);

	// The spot just inside the city's gate: the working gate's live arrival marker; an open city, or
	// a gate without data, the live marker of an enabled gate that still has teleport data, else the
	// vanilla numbers. The same numbers are the city's place in Tamriel when it is open.
	Arrival InsideArrival(std::span<const Gate> a_gates, const City& a_city);

	// ---------- texts ----------

	std::string NoCellMessage(std::string_view a_world, std::int32_t a_x, std::int32_t a_y);
	std::string WhichCellMessage(std::string_view a_world);
	std::string OpenCityMessage(std::string_view a_city);
}
