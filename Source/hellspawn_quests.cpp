/**
 * @file hellspawn_quests.cpp
 *
 * Implementation of the single player quests taken from Hellspawn.
 */
#include "hellspawn_quests.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <string_view>

#include "diablo_msg.hpp"
#include "engine/direction.hpp"
#include "engine/light_tables.hpp"
#include "engine/load_file.hpp"
#include "engine/palette.h"
#include "interfac.h"
#include "levels/dun_tile_data.hpp"
#include "levels/gendung.h"
#include "levels/tile_properties.hpp"
#include "missiles.h"
#include "multi.h"
#include "objects.h"
#include "quests.h"
#include "tables/monstdat.h"
#include "utils/endian_swap.hpp"
#include "utils/is_of.hpp"
#include "utils/language.h"
#include "utils/status_macros.hpp"

namespace devilution {

namespace {

enum class ForestQuest : uint8_t {
	NotStarted,
	Accepted,
	AndarielAwake,
	Done,
	Thanked,
};

// These positions match the marks in levels/hellspawn/forest.dun.
constexpr Point ForestStart { 64, 60 };
constexpr Point ForestExit { 64, 58 };
constexpr Point ForestLight { 58, 26 };
constexpr uint16_t SolidBlackPiece = 426;
constexpr int SolidRockTile = 63;

/** The state lives in a field that the Chamber of Bone never uses, so that it is saved and loaded with the game. */
uint8_t &ForestQuestField()
{
	return Quests[Q_SCHAMB]._qvar2;
}

ForestQuest GetForestQuest()
{
	return static_cast<ForestQuest>(ForestQuestField());
}

void SetForestQuest(ForestQuest state)
{
	ForestQuestField() = static_cast<uint8_t>(state);
}

bool HasHellspawnQuests()
{
	return !gbIsMultiplayer && !gbIsSpawn && MyPlayer != nullptr;
}

bool IsInForest()
{
	return setlevel && setlvlnum == SL_FOREST;
}

void EnsureRedPortal(Point position)
{
	for (const Missile &missile : Missiles) {
		if (missile._mitype == MissileID::RedPortal && missile.position.tile == position)
			return;
	}
	AddMissile(position, position, Direction::South, MissileID::RedPortal, TARGET_MONSTERS, *MyPlayer, 0, 0);
}

UniqueMonsterType FindAndariel()
{
	for (size_t i = 0; i < UniqueMonstersData.size(); i++) {
		if (UniqueMonstersData[i].mName == "Andariel")
			return static_cast<UniqueMonsterType>(i);
	}
	return UniqueMonsterType::None;
}

Point FindFreeTileNear(Point center)
{
	for (int radius = 0; radius <= 3; radius++) {
		for (int y = -radius; y <= radius; y++) {
			for (int x = -radius; x <= radius; x++) {
				const Point tile = center + Displacement { x, y };
				if (std::max(std::abs(x), std::abs(y)) == radius && InDungeonBounds(tile) && !IsTileSolid(tile)
				    && dMonster[tile.x][tile.y] == 0 && dPlayer[tile.x][tile.y] == 0 && !IsObjectAtPosition(tile))
					return tile;
			}
		}
	}
	return center;
}

void CheckForest()
{
	if (GetForestQuest() == ForestQuest::Accepted) {
		const Point player = MyPlayer->position.tile;
		if (std::max(std::abs(player.x - ForestLight.x), std::abs(player.y - ForestLight.y)) > 1) {
			EnsureRedPortal(ForestLight);
			return;
		}
		if (!SpawnUniqueMonster(FindFreeTileNear(ForestLight), FindAndariel()))
			return;
		for (Missile &missile : Missiles) {
			if (missile._mitype == MissileID::RedPortal)
				missile.duration = 0;
		}
		SetForestQuest(ForestQuest::AndarielAwake);
		MyPlayer->Say(HeroSpeech::TimeToDie);
		InitDiabloMsg(_("Andariel has awakened!"));
	}
	if (MyPlayer->_pmode == PM_STAND && IsForestExit(MyPlayer->position.tile))
		StartNewLvl(*MyPlayer, WM_DIABRTNLVL, 0);
}

void CheckForestEntrance()
{
	static bool wasAtEntrance = false;
	const bool isAtEntrance = MyPlayer->_pmode == PM_STAND && IsForestEntrance(MyPlayer->position.tile);
	const bool hasArrived = isAtEntrance && !wasAtEntrance;
	wasAtEntrance = isAtEntrance;
	if (!hasArrived)
		return;

	if (MyPlayer->getCharacterLevel() < ForestMinLevel) {
		InitDiabloMsg(_("You need level 18 to enter the Forest"));
	} else if (GetForestQuest() == ForestQuest::NotStarted) {
		InitDiabloMsg(_("Talk to Gillian first"));
	} else {
		wasAtEntrance = false;
		setlvltype = DTYPE_CATHEDRAL;
		StartNewLvl(*MyPlayer, WM_DIABSETLVL, SL_FOREST);
	}
}

void CheckButcherPortal()
{
	const Quest &quest = Quests[Q_BUTCHER];
	if (currlevel != quest._qlevel || quest._qvar2 == 0 || quest._qactive == QUEST_DONE)
		return;
	EnsureRedPortal(quest.position);
	if (MyPlayer->_pmode == PM_STAND && MyPlayer->position.tile == quest.position) {
		setlvltype = DTYPE_CATHEDRAL;
		StartNewLvl(*MyPlayer, WM_DIABSETLVL, SL_BUTCHERLAIR);
	}
}

/** The regular tables follow the color ramps of the dungeon palettes, so look for the closest town color instead. */
void MakeForestLightTables()
{
	constexpr int NumLevelColors = 128;
	constexpr int Darkest = 15;
	for (int shade = 1; shade < Darkest; shade++) {
		const int brightness = Darkest - shade;
		for (int i = 1; i < NumLevelColors; i++) {
			const SDL_Color &source = logical_palette[i];
			const int r = source.r * brightness / Darkest;
			const int g = source.g * brightness / Darkest;
			const int b = source.b * brightness / Darkest;
			int bestDistance = std::numeric_limits<int>::max();
			for (int j = 0; j < NumLevelColors; j++) {
				const int dr = logical_palette[j].r - r;
				const int dg = logical_palette[j].g - g;
				const int db = logical_palette[j].b - b;
				const int distance = (2 * dr * dr) + (4 * dg * dg) + (3 * db * db);
				if (distance < bestDistance) {
					bestDistance = distance;
					LightTables[shade][i] = static_cast<uint8_t>(j);
				}
			}
		}
	}
}

_speech_id FindSpeech(std::string_view id, _speech_id fallback)
{
	return ParseSpeechId(id).value_or(fallback);
}

} // namespace

std::expected<void, std::string> LoadForest()
{
	constexpr char Path[] = "levels\\hellspawn\\forest.dun";
	RETURN_IF_ERROR(LoadDungeonBase(Path, ForestStart, 0, 0));
	memset(dungeon, 0, sizeof(dungeon)); // The automap has no shapes for town tiles in a dungeon.

	auto dunData = LoadFileInMem<uint16_t>(Path);
	const WorldTileSize size = GetDunSize(dunData.get());
	const uint16_t *tileLayer = &dunData[2];
	std::fill_n(&dPiece[0][0], MAXDUNX * MAXDUNY, SolidBlackPiece);

	const auto pieceAt = [](int tileId, int x, int y) -> uint16_t {
		const MegaTile &mega = pMegaTiles[tileId - 1];
		const std::array<uint16_t, 4> pieces { mega.micro1, mega.micro2, mega.micro3, mega.micro4 };
		return Swap16LE(pieces[((y % 2) * 2) + (x % 2)]);
	};

	const int width = 2 * size.width;
	const int height = 2 * size.height;
	const Point origin = Point { 0, 0 }.megaToWorld();
	for (int y = 0; y < height; y++) {
		for (int x = 0; x < width; x++) {
			const Point tile = origin + Displacement { x, y };
			const int tileId = Swap16LE(tileLayer[((y / 2) * size.width) + (x / 2)]);
			if (tileId != 0)
				dPiece[tile.x][tile.y] = pieceAt(tileId, x, y);
			const bool isBorder = x == 0 || y == 0 || x == width - 1 || y == height - 1;
			if (isBorder && !IsTileSolid(tile))
				dPiece[tile.x][tile.y] = pieceAt(SolidRockTile, x, y);
		}
	}

	LoadRndLvlPal(DTYPE_TOWN);
	MakeForestLightTables();
	return {};
}

bool IsForestEntrance(Point position)
{
	return !gbIsMultiplayer && !setlevel && leveltype == DTYPE_TOWN
	    && position.x >= 9 && position.x <= 10 && position.y >= 49 && position.y <= 54;
}

bool IsForestExit(Point position)
{
	return IsInForest() && position.x >= ForestExit.x && position.x <= ForestExit.x + 1
	    && position.y >= ForestExit.y && position.y <= ForestExit.y + 1;
}

Point GetForestExit()
{
	return ForestExit;
}

Point GetButcherLairReturnPosition()
{
	const Point portal = Quests[Q_BUTCHER].position;
	// Standing on the portal would take the hero straight back to the lair.
	for (const Direction direction : { Direction::South, Direction::SouthWest, Direction::SouthEast, Direction::West,
	         Direction::East, Direction::NorthWest, Direction::NorthEast, Direction::North }) {
		const Point tile = portal + direction;
		if (InDungeonBounds(tile) && !IsTileSolid(tile) && !IsObjectAtPosition(tile))
			return tile;
	}
	return portal + Direction::South;
}

bool IsForestQuestDone()
{
	return GetForestQuest() >= ForestQuest::Done;
}

void CheckHellspawnQuests()
{
	if (!HasHellspawnQuests())
		return;
	if (IsInForest())
		CheckForest();
	else if (!setlevel && leveltype == DTYPE_TOWN)
		CheckForestEntrance();
	else if (!setlevel)
		CheckButcherPortal();
}

bool OpenButcherLair(const Player &caster, Point portalPosition)
{
	Quest &quest = Quests[Q_BUTCHER];
	if (!HasHellspawnQuests() || setlevel || !quest.IsAvailable() || quest._qactive == QUEST_DONE || quest._qvar2 != 0)
		return false;
	const Displacement inRoom = caster.position.tile - SetPiece.position.megaToWorld();
	if (inRoom.deltaX < 0 || inRoom.deltaY < 0 || inRoom.deltaX >= SetPiece.size.width * 2 || inRoom.deltaY >= SetPiece.size.height * 2)
		return false;
	quest.position = portalPosition;
	quest._qvar2 = 1;
	return true;
}

void CheckAndarielKill(const Monster &monster)
{
	if (!HasHellspawnQuests() || !IsInForest() || GetForestQuest() != ForestQuest::AndarielAwake
	    || !monster.isUnique() || monster.uniqueType != FindAndariel())
		return;
	SetForestQuest(ForestQuest::Done);
	MyPlayer->_pStatPts += 5;
	MyPlayer->Say(HeroSpeech::YoullLureNoMoreMenToTheirDeaths, 30);
	InitDiabloMsg(_("Andariel defeated: +5 stat points"));
}

_speech_id GetForestSpeech(_talker_id towner)
{
	if (!HasHellspawnQuests() || MyPlayer->getCharacterLevel() < ForestMinLevel || IsForestQuestDone())
		return TEXT_NONE;
	const bool isNew = GetForestQuest() == ForestQuest::NotStarted;
	if (towner == TOWN_BMAID)
		return FindSpeech(isNew ? "NDS_SUCC_GILLIAN21" : "NDS_SUCC_GILLIAN22", TEXT_NONE);
	if (isNew)
		return TEXT_NONE;
	switch (towner) {
	case TOWN_HEALER: return FindSpeech("NDS_SUCC_PEPIN4", TEXT_NONE);
	case TOWN_STORY: return FindSpeech("NDS_SUCC_CAIN6", TEXT_NONE);
	case TOWN_WITCH: return FindSpeech("NDS_SUCC_ADRIA6", TEXT_NONE);
	case TOWN_TAVERN: return FindSpeech("NDS_SUCC_OGDEN4", TEXT_NONE);
	case TOWN_SMITH: return FindSpeech("NDS_SUCC_GRISWOLD6", TEXT_NONE);
	case TOWN_PEGBOY: return FindSpeech("NDS_SUCC_WIRT6", TEXT_NONE);
	default: return TEXT_NONE;
	}
}

void AcceptForestQuest(_talker_id towner)
{
	if (towner == TOWN_BMAID && GetForestQuest() == ForestQuest::NotStarted)
		SetForestQuest(ForestQuest::Accepted);
}

_speech_id TakeForestThanks(_talker_id towner, _speech_id gossip)
{
	if (!HasHellspawnQuests() || towner != TOWN_BMAID || GetForestQuest() != ForestQuest::Done)
		return gossip;
	SetForestQuest(ForestQuest::Thanked);
	return FindSpeech("NDS_SUCC_GILLIAN23", gossip);
}

_speech_id GetButcherSpeech(_talker_id towner, _speech_id original)
{
	if (!HasHellspawnQuests())
		return original;
	static std::array<uint8_t, 256> timesAsked {};
	const unsigned turn = timesAsked[towner]++;
	switch (towner) {
	case TOWN_PEGBOY:
		if (turn % 3 == 0)
			return original;
		return FindSpeech(turn % 3 == 1 ? "NDS_BUTCH_WIRT21" : "NDS_BUTCH_WIRT22", original);
	case TOWN_TAVERN: return turn % 2 == 0 ? original : FindSpeech("NDS_BUTCH_OGDEN9", original);
	case TOWN_WITCH: return turn % 2 == 0 ? original : FindSpeech("NDS_BUTCH_ADRIA11", original);
	case TOWN_DRUNK: return turn % 2 == 0 ? original : FindSpeech("NDS_BUTCH_FARNHAM11", original);
	default: return original;
	}
}

bool TownerHasNewQuest(_talker_id towner)
{
	if (!HasHellspawnQuests())
		return false;
	switch (towner) {
	case TOWN_BMAID:
		return MyPlayer->getCharacterLevel() >= ForestMinLevel && GetForestQuest() == ForestQuest::NotStarted;
	case TOWN_DEADGUY: {
		const Quest &quest = Quests[Q_BUTCHER];
		return IsNoneOf(quest._qactive, QUEST_NOTAVAIL, QUEST_DONE) && quest._qvar1 != 1;
	}
	case TOWN_FARMER:
		return IsAnyOf(Quests[Q_FARMER]._qactive, QUEST_INIT, QUEST_NOTAVAIL)
		    && (MyPlayer->_pLvlVisited[9] || MyPlayer->getCharacterLevel() >= 15);
	case TOWN_GIRL:
		return IsAnyOf(Quests[Q_GIRL]._qactive, QUEST_INIT, QUEST_NOTAVAIL);
	default:
		return false;
	}
}

} // namespace devilution
