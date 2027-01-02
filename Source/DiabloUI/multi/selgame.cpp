#ifdef __3DS__
#include "DiabloUI/multi/selserver.h"
#endif
#include "DiabloUI/multi/selgame.h"

#include <algorithm>
#include <functional>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef USE_SDL3
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_timer.h>
#else
#include <SDL.h>
#endif

#include "DiabloUI/diabloui.h"
#include "DiabloUI/hero/selhero.h"
#include "DiabloUI/scrollbar.h"
#include "DiabloUI/selok.h"
#include "DiabloUI/ui_flags.hpp"
#include "DiabloUI/ui_item.h"
#include "config.h"
#include "dvlnet/hellsgate_client.h"
#include "dvlnet/packet.h"
#ifdef __3DS__
#include "controls/input.h"
#include "pfile.h"
#include "platform/ctr/network_progress.hpp"
#include "platform/ctr/zerotier_log.hpp"
#endif
#include "diablo.h"
#include "engine/point.hpp"
#include "engine/render/text_render.hpp"
#include "levels/gendung.h"
#include "menu.h"
#if defined(__3DS__) && !defined(DISABLE_ZERO_TIER)
#include "dvlnet/zerotier_native.h"
#endif
#include "multi.h"
#include "options.h"
#include "storm/storm_net.hpp"
#include "utils/format.hpp"
#include "utils/language.h"
#include "utils/str_cat.hpp"
#include "utils/ui_fwd.h"
#include "utils/utf8.hpp"

namespace devilution {

char selgame_Label[32];
char selgame_Ip[129] = "";
char selgame_Password[16] = "";
char selgame_Description[512];
std::string selgame_Title;
bool selgame_enteringGame;
size_t selgame_selectedGame;
bool selgame_endMenu;
int *gdwPlayerId;
_difficulty nDifficulty;
int nTickRate;
int heroLevel;

static GameData *m_game_data;
extern int provider;

#ifdef __3DS__
#define DESCRIPTION_WIDTH 540
#else
#define DESCRIPTION_WIDTH 205
#endif

void SearchRooms(size_t value);
void OpenMyWorld();

namespace {

#if defined(__3DS__) && defined(DISABLE_ZERO_TIER)
/** SELCONN_ZT is local wireless here: nearby games are listed, and there are no game IDs. */
constexpr bool IsLocalWireless = true;
#else
constexpr bool IsLocalWireless = false;
#endif

/** The rooms of an online server have their own screen, after the menu to create or search for one. */
bool ShowingRooms;
constexpr int ItemSearchRooms = -2;
constexpr int ItemLeaveRooms = -3;
constexpr int ItemMyWorld = -4;
/** The private room being created is the world that the server keeps for this account. */
bool CreatingWorld;

/** Games can be chosen from a list, which refreshes itself. */
bool HasGameList()
{
	return provider == SELCONN_ZT || (provider == SELCONN_ONLINE && ShowingRooms);
}

/** The name of an online room changes with its number of players; its ID does not. */
const std::string &GameKey(const GameInfo &game)
{
	return game.id.empty() ? game.name : game.id;
}

const char *title = "";

std::vector<std::unique_ptr<UiListItem>> vecSelGameDlgItems;
std::vector<std::unique_ptr<UiItemBase>> vecSelGameDialog;
std::vector<GameInfo> Gamelist;
uint32_t firstPublicGameInfoRequestSend = 0;
uint32_t lastPublicGameRequest = 0;
uint32_t lastPublicGameUpdate = 0;
uint32_t publicGameSearchStart = 0;
size_t HighlightedItem;
#ifdef __3DS__
constexpr uint32_t PublicRequestStartupTimeout = 30000;
constexpr uint32_t PublicDiscoveryWait = 5000;
#else
constexpr uint32_t PublicRequestStartupTimeout = 10000;
constexpr uint32_t PublicDiscoveryWait = 2000;
#endif

#ifdef __3DS__
uint32_t ConnectionProgressTick;
uint32_t ConnectionStarted;
void RenderConnectionProgress()
{
	const uint32_t now = SDL_GetTicks();
	if (now - ConnectionProgressTick < 100) return;
	ConnectionProgressTick = now;
	SDL_Event event;
	while (PollEvent(&event)) { /* Do not allow a second operation mid-join. */ }
	UiClearScreen();
	// Not the previous menu: it would stay on screen, with the wrong colors, while the game starts loading.
	const std::string progress = std::string(_("Loading...")) + " " + std::to_string((now - ConnectionStarted) / 1000) + "s";
	DrawString(Surface(DiabloUiSurface()), progress, { { 32, 108 }, { 576, 24 } },
	    { .flags = UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize12 | UiFlags::ColorUiSilver });
	UiFadeIn();
}
#endif
bool RunNetworkOperation(const std::function<bool()> &operation)
{
#ifdef __3DS__
	struct ProgressGuard {
		~ProgressGuard() { CtrNetworkProgressCallback = nullptr; }
	} guard;
	ConnectionStarted = SDL_GetTicks();
	ConnectionProgressTick = ConnectionStarted - 100;
	CtrNetworkProgressCallback = RenderConnectionProgress;
	RenderConnectionProgress();
#endif
	return operation();
}

std::string GeneratePublicGameName()
{
	if (IsLocalWireless)
		return StrCat("3DS-", 1000 + net::packet_out::GenerateCookie() % 9000);

	int maxNum = 0;
	auto checkName = [&](const std::string &name) {
		constexpr std::string_view prefix = "Public_";
		if (name.size() > prefix.size() && SDL_strncasecmp(name.c_str(), prefix.data(), prefix.size()) == 0) {
			char *end = nullptr;
			long val = std::strtol(name.c_str() + prefix.size(), &end, 10);
			if (end != nullptr && *end == '\0' && val > maxNum && val < std::numeric_limits<int>::max()) {
				maxNum = static_cast<int>(val);
			}
		}
	};

	std::vector<GameInfo> gamelist = DvlNet_GetGamelist();
	for (const auto &game : gamelist)
		checkName(game.name);
	for (const auto &game : Gamelist)
		checkName(game.name);

	return "Public_" + std::to_string(maxNum + 1);
}

bool IsPrivateGameId(std::string_view name)
{
	return name.size() == 6 && SDL_strncasecmp(name.data(), "PR", 2) == 0
	    && std::all_of(name.begin() + 2, name.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::string GeneratePrivateGameId()
{
	std::vector<GameInfo> gamelist = DvlNet_GetGamelist();
	const auto nextNumber = [] { return 1000 + net::packet_out::GenerateCookie() % 9000; };

	for (int attempts = 0; attempts < 1000; ++attempts) {
		std::string id = "PR" + std::to_string(nextNumber());
		bool collision = false;
		for (const auto &game : gamelist) {
			if (SDL_strcasecmp(game.name.c_str(), id.c_str()) == 0) {
				collision = true;
				break;
			}
		}
		if (!collision) {
			for (const auto &game : Gamelist) {
				if (SDL_strcasecmp(game.name.c_str(), id.c_str()) == 0) {
					collision = true;
					break;
				}
			}
		}
		if (!collision)
			return id;
	}
	return "PR" + std::to_string(nextNumber());
}

void selgame_FreeVectors()
{
	vecSelGameDlgItems.clear();

	vecSelGameDialog.clear();
}

void selgame_Init()
{
	LoadBackgroundArt("ui_art\\selgame");
	LoadScrollBar();
}

void selgame_Free()
{
	ArtBackground = std::nullopt;
	UnloadScrollBar();
	selgame_FreeVectors();
}

bool IsGameCompatible(const GameData &data)
{
	// TODO GetGameId is now only used cosmetic (gamelist icon), we need to check the enabled mods in addition to the below check
	return data.versionMajor == PROJECT_VERSION_MAJOR
	    && data.versionMinor == PROJECT_VERSION_MINOR
	    && data.versionPatch == PROJECT_VERSION_PATCH
	    && data.isSpawn == (gbIsSpawn ? 1 : 0)
	    && (provider != SELCONN_ONLINE || data.programid == GetGameId());
}

static std::string GetErrorMessageIncompatibility(const GameData &data)
{
	if (data.isSpawn != (gbIsSpawn ? 1 : 0)) {
		if (data.isSpawn)
			return std::string(_("The host is running the shareware edition."));
		else
			return std::string(_("You need to full version of the game to join this game."));
	}
	if (provider == SELCONN_ONLINE && data.programid != GetGameId()
	    && data.versionMajor == PROJECT_VERSION_MAJOR && data.versionMinor == PROJECT_VERSION_MINOR && data.versionPatch == PROJECT_VERSION_PATCH)
		return std::string(_("Diablo heroes and Hellfire heroes cannot play together. Choose a hero of the other game."));
	return FormatRuntime(_(/* TRANSLATORS: Error message when somebody tries to join a game running another version. */ "Your version {:s} does not match the host {:d}.{:d}.{:d}."), PROJECT_VERSION, data.versionMajor, data.versionMinor, data.versionPatch);
}

void UiInitGameSelectionList(std::string_view search)
{
	selgame_enteringGame = false;
	selgame_selectedGame = 0;
	CreatingWorld = false;

	if (provider == SELCONN_LOOPBACK) {
		selgame_enteringGame = true;
		selgame_GameSelection_Select(0);
		return;
	}

	if (provider == SELCONN_ZT) {
		CopyUtf8(selgame_Ip, GetOptions().Network.szPreviousZTGame, sizeof(selgame_Ip));
	} else if (provider == SELCONN_ONLINE) {
		CopyUtf8(selgame_Ip, net::HellsgateFilter(), sizeof(selgame_Ip));
	} else {
		CopyUtf8(selgame_Ip, GetOptions().Network.szPreviousHost, sizeof(selgame_Ip));
	}

	selgame_FreeVectors();

	selgame_Label[0] = '\0';

	UiAddBackground(&vecSelGameDialog, false);
#ifndef __3DS__
	UiAddLogo(&vecSelGameDialog);
#endif

	const Point uiPosition = GetUIRectangle().position;

#ifdef __3DS__
	const SDL_Rect rectScrollbar = { (Sint16)(uiPosition.x + 500), 280, 25, 180 };
	vecSelGameDialog.push_back(std::make_unique<UiScrollbar>((*ArtScrollBarBackground)[0], (*ArtScrollBarThumb)[0], *ArtScrollBarArrow, rectScrollbar));

	const SDL_Rect rect1 = { (Sint16)(uiPosition.x + 20), 15, 600, 32 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_(ConnectionNames[provider]).data(), rect1, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	const SDL_Rect rect2 = { (Sint16)(uiPosition.x + 50), 52, 540, 26 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Description:").data(), rect2, UiFlags::FontSize24 | UiFlags::ColorUiSilver));

	const SDL_Rect rect3 = { (Sint16)(uiPosition.x + 50), 80, DESCRIPTION_WIDTH, 145 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(selgame_Description, rect3, UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 18));

	static std::string listTitle;
	if (provider != SELCONN_ONLINE || !ShowingRooms)
		listTitle = _("Select Action");
	else if (net::HellsgateFilter().empty())
		listTitle = _("Open rooms");
	else
		listTitle = FormatRuntime(_("Rooms with \"{:s}\""), net::HellsgateFilter());
	const SDL_Rect rect4 = { (Sint16)(uiPosition.x + 20), 248, 600, 26 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(listTitle.c_str(), rect4, UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiSilver, 3));
#else
	const SDL_Rect rectScrollbar = { (Sint16)(uiPosition.x + 590), (Sint16)(uiPosition.y + 244), 25, 178 };
	vecSelGameDialog.push_back(std::make_unique<UiScrollbar>((*ArtScrollBarBackground)[0], (*ArtScrollBarThumb)[0], *ArtScrollBarArrow, rectScrollbar));

	const SDL_Rect rect1 = { (Sint16)(uiPosition.x + 24), (Sint16)(uiPosition.y + 161), 590, 35 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_(ConnectionNames[provider]).data(), rect1, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	const SDL_Rect rect2 = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 211), 205, 192 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Description:").data(), rect2, UiFlags::FontSize24 | UiFlags::ColorUiSilver));

	const SDL_Rect rect3 = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 256), DESCRIPTION_WIDTH, 192 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(selgame_Description, rect3, UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 16));

	const SDL_Rect rect4 = { (Sint16)(uiPosition.x + 300), (Sint16)(uiPosition.y + 211), 295, 33 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Select Action").data(), rect4, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));
#endif

	if (provider == SELCONN_ZT && IsLocalWireless) {
		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Create Game"), 1, UiFlags::ColorUiGold));
	} else if (provider == SELCONN_ZT) {
		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Create Public Game"), 1, UiFlags::ColorUiGold));
		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Create Private Game"), 0, UiFlags::ColorUiGold));
	} else if (provider == SELCONN_ONLINE) {
		if (!ShowingRooms) {
			vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Search for a room"), ItemSearchRooms, UiFlags::ColorUiGold));
			vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Join with an ID"), 2, UiFlags::ColorUiGold));
			vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("New public room"), 1, UiFlags::ColorUiGold));
			vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("New private room"), 0, UiFlags::ColorUiGold));
#ifdef __3DS__
			vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("My world"), ItemMyWorld, UiFlags::ColorUiGold));
#endif
		}
	} else {
#ifdef __3DS__
		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Host Game"), 1, UiFlags::ColorUiGold));
#else
#ifdef PACKET_ENCRYPTION
		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Create Game"), 0, UiFlags::ColorUiGold));
#endif
		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Create Public Game"), 1, UiFlags::ColorUiGold));
#endif
	}
	if (provider != SELCONN_ONLINE && (provider != SELCONN_ZT || !IsLocalWireless))
		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Join Game"), 2, UiFlags::ColorUiGold));

	if (HasGameList()) {
		if (provider != SELCONN_ONLINE) {
			vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(std::string_view {}, -1, UiFlags::ElementDisabled));
			vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(IsLocalWireless ? _("Nearby games") : _("Public Games"), -1, UiFlags::ElementDisabled | UiFlags::ColorWhitegold));
		}

		if (Gamelist.empty()) {
			// We expect the game list to be received after 3 seconds
			if (provider == SELCONN_ONLINE) {
				const std::string_view status = !net::HellsgateListReceived() ? _("Loading...") : net::HellsgateListError().empty() ? _("No rooms yet") : _("Loading failed");
				vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(status, -1, UiFlags::ElementDisabled | UiFlags::ColorUiSilver));
			} else
#if defined(__3DS__) && !defined(DISABLE_ZERO_TIER)
			if (!net::zerotier_network_ready())
				vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("ZeroTier disconnected. Retry Multiplayer."), -1, UiFlags::ElementDisabled | UiFlags::ColorUiSilver));
			else
#endif
			if (IsLocalWireless)
				vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Searching..."), -1, UiFlags::ElementDisabled | UiFlags::ColorUiSilver));
			else if (firstPublicGameInfoRequestSend == 0 && SDL_GetTicks() - publicGameSearchStart >= PublicRequestStartupTimeout)
				vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Unable to request public games."), -1, UiFlags::ElementDisabled | UiFlags::ColorUiSilver));
			else if (firstPublicGameInfoRequestSend == 0 || (SDL_GetTicks() - firstPublicGameInfoRequestSend) < PublicDiscoveryWait)
				vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Loading..."), -1, UiFlags::ElementDisabled | UiFlags::ColorUiSilver));
			else
				vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("None"), -1, UiFlags::ElementDisabled | UiFlags::ColorUiSilver));
		} else {
			for (unsigned i = 0; i < Gamelist.size(); i++) {
				vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(std::string_view(Gamelist[i].name), i + 3, UiFlags::ColorUiGold));
			}
		}
		if (provider == SELCONN_ONLINE)
			vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Back"), ItemLeaveRooms, UiFlags::ColorUiGold));
	}

#ifdef __3DS__
	const int actionHeight = HasGameList() ? 30 : 36;
	const int actionCount = static_cast<int>(std::min<size_t>(6, vecSelGameDlgItems.size()));
	// Reserve the heading above the six-row ZeroTier lobby; LAN actions stay centered.
	const int actionTop = HasGameList() ? 280 : 240 + (240 - actionCount * actionHeight) / 2;
	vecSelGameDialog.push_back(std::make_unique<UiList>(vecSelGameDlgItems, 6, uiPosition.x + 20, actionTop, 600, actionHeight, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize24));
#else
	vecSelGameDialog.push_back(std::make_unique<UiList>(vecSelGameDlgItems, 6, uiPosition.x + 305, (uiPosition.y + 255), 285, 26, UiFlags::AlignCenter | UiFlags::FontSize24));

	const SDL_Rect rect5 = { (Sint16)(uiPosition.x + 299), (Sint16)(uiPosition.y + 427), 140, 35 };
	vecSelGameDialog.push_back(std::make_unique<UiArtTextButton>(_("OK"), &UiFocusNavigationSelect, rect5, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

	const SDL_Rect rect6 = { (Sint16)(uiPosition.x + 449), (Sint16)(uiPosition.y + 427), 140, 35 };
	vecSelGameDialog.push_back(std::make_unique<UiArtTextButton>(_("CANCEL"), &UiFocusNavigationEsc, rect6, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));
#endif

	auto selectFn = [](size_t index) {
		// UiListItem::m_value could be different from
		// the index if packet encryption is disabled
		const int itemValue = vecSelGameDlgItems[index]->m_value;
		if (itemValue == ItemSearchRooms) {
			selgame_Ip[0] = '\0';
			SearchRooms(0);
		} else if (itemValue == ItemLeaveRooms) {
			selgame_GameSelection_Esc();
#ifdef __3DS__
		} else if (itemValue == ItemMyWorld) {
			OpenMyWorld();
#endif
		} else if (itemValue >= 0) {
			selgame_GameSelection_Select(itemValue);
		}
	};

	if (!search.empty()) {
		for (size_t i = 0; i < vecSelGameDlgItems.size(); i++) {
			const int gameIndex = vecSelGameDlgItems[i]->m_value - 3;
			if (gameIndex < 0)
				continue;
			if (search == GameKey(Gamelist[gameIndex]))
				HighlightedItem = i;
		}
	}

	if (HighlightedItem >= vecSelGameDlgItems.size()) {
		HighlightedItem = vecSelGameDlgItems.size() - 1;
	}
	// Never start on a line that only informs, such as "Loading...": there is no game behind it.
	while (HasAnyOf(vecSelGameDlgItems[HighlightedItem]->uiFlags, UiFlags::ElementDisabled) && HighlightedItem + 1 < vecSelGameDlgItems.size())
		HighlightedItem++;

	UiInitList(selgame_GameSelection_Focus, selectFn, selgame_GameSelection_Esc, vecSelGameDialog, true, nullptr, nullptr, HighlightedItem);
}

} // namespace

void selgame_GameSelection_Init()
{
	UiInitGameSelectionList("");
}

void selgame_GameSelection_Focus(size_t value)
{
	HighlightedItem = value;
	const UiListItem &item = *vecSelGameDlgItems[value];
	switch (item.m_value) {
	case ItemSearchRooms:
		CopyUtf8(selgame_Description, _("See the public rooms with a free place and join one."), sizeof(selgame_Description));
		break;
	case ItemMyWorld:
		CopyUtf8(selgame_Description, _("Your private world. The server keeps its dungeon and its quests, to go on another day."), sizeof(selgame_Description));
		break;
	case ItemLeaveRooms:
		CopyUtf8(selgame_Description, _("Choose a room to join. The list updates by itself."), sizeof(selgame_Description));
		break;
	case 0:
		if (provider == SELCONN_ONLINE) {
			CopyUtf8(selgame_Description, _("Create a room that only players with its password can join."), sizeof(selgame_Description));
		} else if (provider == SELCONN_ZT) {
			CopyUtf8(selgame_Description, _("Create a new private game that players can join with a Game ID."), sizeof(selgame_Description));
		} else {
			CopyUtf8(selgame_Description, _("Create a new game with a difficulty setting of your choice."), sizeof(selgame_Description));
		}
		break;
	case 1:
		if (provider == SELCONN_ONLINE) {
			CopyUtf8(selgame_Description, _("Create a room that any player of the server can join."), sizeof(selgame_Description));
		} else if (provider == SELCONN_ZT && IsLocalWireless) {
			CopyUtf8(selgame_Description, _("Create a game that nearby 3DS consoles can join, without a router."), sizeof(selgame_Description));
		} else if (provider == SELCONN_ZT) {
			CopyUtf8(selgame_Description, _("Create a new public game that anyone can join with a difficulty setting of your choice."), sizeof(selgame_Description));
		} else {
			CopyUtf8(selgame_Description, _("Host a new game on your local network that other players can join."), sizeof(selgame_Description));
		}
		break;
	case 2:
		if (provider == SELCONN_ONLINE) {
			CopyUtf8(selgame_Description, _("Enter the ID of a room. It is the only way to find a private room, which also asks for its password."), sizeof(selgame_Description));
		} else if (provider == SELCONN_ZT) {
			CopyUtf8(selgame_Description, _("Enter Game ID to join a game already in progress."), sizeof(selgame_Description));
		} else {
			#ifdef __3DS__
			CopyUtf8(selgame_Description, _("Enter address"), sizeof(selgame_Description));
#else
			CopyUtf8(selgame_Description, _("Enter an IP or a hostname to join a game already in progress."), sizeof(selgame_Description));
#endif
		}
		break;
	default:
		if (item.m_value < 3 || static_cast<size_t>(item.m_value - 3) >= Gamelist.size()) {
			selgame_Description[0] = '\0';
			break;
		}
		const GameInfo &gameInfo = Gamelist[item.m_value - 3];
		std::string infoString = std::string(gameInfo.isLocked ? _("This room has a password.") : _("Join the public game already in progress."));
		infoString.append("\n\n");
		if (IsGameCompatible(gameInfo.gameData)) {
			std::string_view difficulty;
			switch (gameInfo.gameData.nDifficulty) {
			case DIFF_NORMAL:
				difficulty = _("Normal");
				break;
			case DIFF_NIGHTMARE:
				difficulty = _("Nightmare");
				break;
			case DIFF_HELL:
				difficulty = _("Hell");
				break;
			}
			infoString.append(FormatRuntime(_(/* TRANSLATORS: {:s} means: Game Difficulty. */ "Difficulty: {:s}"), difficulty));
			infoString += '\n';
			switch (gameInfo.gameData.nTickRate) {
			case 20:
				infoString.append(_("Speed: Normal"));
				break;
			case 25:
				infoString.append(_("Speed: Fast"));
				break;
			case 30:
				infoString.append(_("Speed: Faster"));
				break;
			case 35:
				infoString.append(_("Speed: Fastest"));
				break;
			default:
				// This should not occur, so no translation is needed
				infoString.append(StrCat("Speed: ", gameInfo.gameData.nTickRate));
				break;
			}
			infoString += '\n';
			infoString.append(_("Players: "));
			for (const auto &playerName : gameInfo.players) {
				infoString.append(playerName);
				infoString += ' ';
			}
			infoString += '\n';
			if ((IsLocalWireless || provider == SELCONN_ONLINE) && !gameInfo.latency)
				; // not reported
			else if (gameInfo.peerIsRelayed.value_or(false))
				infoString.append(FormatRuntime(_("Ping: {:d} ms (RELAYED)"), gameInfo.latency.value_or(0)));
			else
				infoString.append(FormatRuntime(_("Ping: {:d} ms"), gameInfo.latency.value_or(0)));
		} else {
			infoString.append(GetErrorMessageIncompatibility(gameInfo.gameData));
		}
		CopyUtf8(selgame_Description, infoString, sizeof(selgame_Description));
		break;
	}
#ifdef __3DS__
	if (provider == SELCONN_TCP) {
		const std::string description = std::string(_("Both players must be connected to the same Wi-Fi network.")) + "\n\n" + selgame_Description;
		CopyUtf8(selgame_Description, description, sizeof(selgame_Description));
	}
	CopyUtf8(selgame_Description, WordWrapString(selgame_Description, DESCRIPTION_WIDTH, GameFont12, 1, CtrTextScale::TopScreen), sizeof(selgame_Description));
#else
	CopyUtf8(selgame_Description, WordWrapString(selgame_Description, DESCRIPTION_WIDTH), sizeof(selgame_Description));
#endif
}

/**
 * @brief Load the current hero level from save file
 * @param pInfo Hero info
 * @return always true
 */
bool UpdateHeroLevel(_uiheroinfo *pInfo)
{
	if (pInfo->saveNumber == gSaveNumber)
		heroLevel = pInfo->level;

	return true;
}

bool IsDifficultyAllowed(int value);

void SearchRooms(size_t /*value*/)
{
	ShowingRooms = true;
	net::SetHellsgateFilter(selgame_Ip);
	DvlNet_ClearGamelist();
	Gamelist.clear();
	lastPublicGameRequest = lastPublicGameUpdate = 0;
	HighlightedItem = 0;
	selgame_GameSelection_Init();
}

#ifdef __3DS__
/** @brief Goes on with the world that the server keeps, or joins the friends that are already in it. */
bool ContinueWorld(const net::HellsgateWorld &world)
{
	*m_game_data = world.gameData;
	pfile_show_pending_hellfire_intro(gSaveNumber);
	SDL_ClearError();
	if (!world.players.empty()) {
		CopyUtf8(selgame_Ip, world.id, sizeof(selgame_Ip));
		CopyUtf8(selgame_Password, world.password, sizeof(selgame_Password));
		return RunNetworkOperation([] { return SNetJoinGame(selgame_Ip, selgame_Password, gdwPlayerId); });
	}
	GameData gameInitInfo = world.gameData;
	SwapGameDataLE(gameInitInfo);
	net::OpenHellsgateWorldNext(true);
	CopyUtf8(selgame_Password, world.password, sizeof(selgame_Password));
	const bool opened = RunNetworkOperation([&] { return SNetCreateGame(nullptr, selgame_Password, reinterpret_cast<char *>(&gameInitInfo), sizeof(gameInitInfo), gdwPlayerId); });
	net::OpenHellsgateWorldNext(false);
	if (opened)
		RestoreWorldOnStart(world.state);
	return opened;
}

/** @brief The world of this account: one at most, so it has to be deleted to start another. */
void OpenMyWorld()
{
	selgame_enteringGame = true;
	gfnHeroInfo(UpdateHeroLevel);
	title = _("My world").data();
	const std::string worldTitle = title;
	UiInitList_clear();
	while (true) {
		net::HellsgateWorld world;
		RunNetworkOperation([&] {
			world = net::FetchHellsgateWorld();
			return true;
		});
		selgame_Free();
		if (!world.error.empty()) {
			UiOnlineMenu(worldTitle, world.error, {});
			break;
		}
		if (world.id.empty()) {
			const int choice = UiOnlineMenu(worldTitle, _("You have no world yet. The server keeps its dungeon and its quests, so that you can go on another day with your friends."), { std::string(_("Create my world")) });
			if (choice != 0)
				break;
			selgame_Init();
			CreatingWorld = true;
			selgame_GameSelection_Select(0);
			return;
		}
		const std::string_view difficulty = world.gameData.nDifficulty == DIFF_HELL ? _("Hell") : world.gameData.nDifficulty == DIFF_NIGHTMARE ? _("Nightmare") : _("Normal");
		std::string text = FormatRuntime(_("ID: {:s}   Password: {:s}"), world.id, world.password);
		text += '\n';
		text += FormatRuntime(_(/* TRANSLATORS: {:s} means: Game Difficulty. */ "Difficulty: {:s}"), difficulty);
		text += '\n';
		text += world.players.empty() ? FormatRuntime(_("Saved: {:s}"), world.savedAt) : FormatRuntime(_("Playing now: {:s}"), world.players);
		const int choice = UiOnlineMenu(worldTitle, text, { std::string(_("Continue")), std::string(_("Delete my world")) });
		if (choice == 1) {
			if (UiOnlineMenu(worldTitle, _("Delete your world? Its dungeon and its quests will be lost. Heroes are kept."), { std::string(_("Delete my world")) }) == 0) {
				std::string error;
				selgame_Init();
				RunNetworkOperation([&] {
					error = net::DeleteHellsgateWorld();
					return true;
				});
				if (!error.empty()) {
					selgame_Free();
					UiOnlineMenu(worldTitle, error, {});
				}
			}
			continue;
		}
		if (choice != 0)
			break;
		if (!IsGameCompatible(world.gameData)) {
			UiOnlineMenu(worldTitle, GetErrorMessageIncompatibility(world.gameData), {});
			continue;
		}
		selgame_Init();
		if (!IsDifficultyAllowed(world.gameData.nDifficulty))
			continue;
		if (ContinueWorld(world)) {
			UiInitList_clear();
			selgame_endMenu = true;
			return;
		}
		std::string error = SDL_GetError();
		if (error.empty())
			error = _("Unknown network error");
		InitGameInfo();
		selgame_Free();
		UiOnlineMenu(worldTitle, error, {});
	}
	selgame_Init();
	selgame_GameSelection_Init();
}
#endif

void selgame_GameSelection_Select(size_t value)
{
	selgame_enteringGame = true;
	selgame_selectedGame = value;

	gfnHeroInfo(UpdateHeroLevel);

	selgame_FreeVectors();

	if (value > 2) {
		const GameInfo &game = Gamelist[value - 3];
		if (provider == SELCONN_ONLINE) {
			CopyUtf8(selgame_Ip, game.id, sizeof(selgame_Ip));
			selgame_Password[0] = '\0';
			if (IsGameCompatible(game.gameData)) {
				title = _(ConnectionNames[provider]).data();
				if (!IsDifficultyAllowed(game.gameData.nDifficulty)) {
					selgame_GameSelection_Init();
					return;
				}
				if (game.isLocked) {
					selgame_Password_Init(value);
					return;
				}
			}
		} else {
			CopyUtf8(selgame_Ip, game.name, sizeof(selgame_Ip));
		}
		selgame_Password_Select(value);
		return;
	}

	UiAddBackground(&vecSelGameDialog, false);
#ifndef __3DS__
	UiAddLogo(&vecSelGameDialog);
#endif

	const Point uiPosition = GetUIRectangle().position;

#ifdef __3DS__
	const SDL_Rect rect1 = { (Sint16)(uiPosition.x + 20), 15, 600, 32 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(&title, rect1, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	const SDL_Rect rect3 = { (Sint16)(uiPosition.x + 50), 65, DESCRIPTION_WIDTH, 160 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(selgame_Description, rect3, UiFlags::AlignCenter | UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 18));

	switch (value) {
	case 0:
	case 1: {
		title = CreatingWorld ? _("My world").data() : (value == 0 && provider == SELCONN_ZT) ? _("Create Private Game").data() : _("Create Game").data();

		const SDL_Rect rect4 = { (Sint16)(uiPosition.x + 20), 248, 600, 26 };
		vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Select Difficulty").data(), rect4, UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiSilver, 3));

		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Normal"), DIFF_NORMAL));
		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Nightmare"), DIFF_NIGHTMARE));
		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Hell"), DIFF_HELL));

		vecSelGameDialog.push_back(std::make_unique<UiList>(vecSelGameDlgItems, vecSelGameDlgItems.size(), uiPosition.x + 20, 240 + (240 - 3 * 34) / 2, 600, 34, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize24 | UiFlags::ColorUiGold));

		UiInitList(selgame_Diff_Focus, selgame_Diff_Select, selgame_Diff_Esc, vecSelGameDialog, true);
		break;
	}
	case 2: {
		selgame_Title = FormatRuntime(_("Join {:s} Games"), _(ConnectionNames[provider]));
		title = selgame_Title.c_str();

		const char *inputHint;
		if (provider == SELCONN_ZT) {
			inputHint = _("Enter Game ID").data();
		} else if (provider == SELCONN_ONLINE) {
			inputHint = _("Room ID or player's name").data();
		} else {
			inputHint = _("Enter address").data();
		}

		const SDL_Rect rect4 = { (Sint16)(uiPosition.x + 20), 248, 600, 26 };
		vecSelGameDialog.push_back(std::make_unique<UiArtText>(inputHint, rect4, UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiSilver, 3));

		const SDL_Rect rect5 = { (Sint16)(uiPosition.x + 48), 310, 544, 33 };
		vecSelGameDialog.push_back(std::make_unique<UiEdit>(inputHint, selgame_Ip, 128, provider == SELCONN_ONLINE, rect5, UiFlags::FontSize24 | UiFlags::ColorUiGold));

		HighlightedItem = 0;
#else
	const SDL_Rect rect1 = { (Sint16)(uiPosition.x + 24), (Sint16)(uiPosition.y + 161), 590, 35 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(&title, rect1, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	const SDL_Rect rect2 = { (Sint16)(uiPosition.x + 34), (Sint16)(uiPosition.y + 211), 205, 33 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(selgame_Label, rect2, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	const SDL_Rect rect3 = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 256), DESCRIPTION_WIDTH, 192 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(selgame_Description, rect3, UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 16));

	switch (value) {
	case 0:
	case 1: {
		title = CreatingWorld ? _("My world").data() : (value == 0 && provider == SELCONN_ZT) ? _("Create Private Game").data() : _("Create Game").data();

		const SDL_Rect rect4 = { (Sint16)(uiPosition.x + 299), (Sint16)(uiPosition.y + 211), 295, 35 };
		vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Select Difficulty").data(), rect4, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Normal"), DIFF_NORMAL));
		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Nightmare"), DIFF_NIGHTMARE));
		vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Hell"), DIFF_HELL));

		vecSelGameDialog.push_back(std::make_unique<UiList>(vecSelGameDlgItems, vecSelGameDlgItems.size(), uiPosition.x + 300, (uiPosition.y + 282), 295, 26, UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiGold));

		const SDL_Rect rect5 = { (Sint16)(uiPosition.x + 299), (Sint16)(uiPosition.y + 427), 140, 35 };
		vecSelGameDialog.push_back(std::make_unique<UiArtTextButton>(_("OK"), &UiFocusNavigationSelect, rect5, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

		const SDL_Rect rect6 = { (Sint16)(uiPosition.x + 449), (Sint16)(uiPosition.y + 427), 140, 35 };
		vecSelGameDialog.push_back(std::make_unique<UiArtTextButton>(_("CANCEL"), &UiFocusNavigationEsc, rect6, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

		UiInitList(selgame_Diff_Focus, selgame_Diff_Select, selgame_Diff_Esc, vecSelGameDialog, true);
		break;
	}
	case 2: {
		selgame_Title = FormatRuntime(_("Join {:s} Games"), _(ConnectionNames[provider]));
		title = selgame_Title.c_str();

		const char *inputHint;
		if (provider == SELCONN_ZT) {
			inputHint = _("Enter Game ID").data();
		} else if (provider == SELCONN_ONLINE) {
			inputHint = _("Room ID or player's name").data();
		} else {
			inputHint = _("Enter address").data();
		}

		const SDL_Rect rect4 = { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 211), 285, 33 };
		vecSelGameDialog.push_back(std::make_unique<UiArtText>(inputHint, rect4, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

		const SDL_Rect rect5 = { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 314), 285, 33 };
		vecSelGameDialog.push_back(std::make_unique<UiEdit>(inputHint, selgame_Ip, 128, provider == SELCONN_ONLINE, rect5, UiFlags::FontSize24 | UiFlags::ColorUiGold));

		const SDL_Rect rect6 = { (Sint16)(uiPosition.x + 299), (Sint16)(uiPosition.y + 427), 140, 35 };
		vecSelGameDialog.push_back(std::make_unique<UiArtTextButton>(_("OK"), &UiFocusNavigationSelect, rect6, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

		const SDL_Rect rect7 = { (Sint16)(uiPosition.x + 449), (Sint16)(uiPosition.y + 427), 140, 35 };
		vecSelGameDialog.push_back(std::make_unique<UiArtTextButton>(_("CANCEL"), &UiFocusNavigationEsc, rect7, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

		HighlightedItem = 0;
#endif

		if (provider == SELCONN_ONLINE) {
			UiInitList(nullptr, SearchRooms, selgame_GameSelection_Init, vecSelGameDialog);
			break;
		}
#if defined(PACKET_ENCRYPTION) && !defined(__3DS__)
		if (provider != SELCONN_ZT) {
			UiInitList(nullptr, selgame_Password_Init, selgame_GameSelection_Init, vecSelGameDialog);
			break;
		}
#endif
		UiInitList(nullptr, [](size_t value) {
			selgame_Password[0] = '\0';
			selgame_Password_Select(value);
		}, selgame_GameSelection_Init, vecSelGameDialog);
		break;
	}
	}
}

void selgame_GameSelection_Esc()
{
	if (provider == SELCONN_ONLINE && ShowingRooms) {
		ShowingRooms = false;
		net::SetHellsgateFilter({});
		HighlightedItem = 0;
		selgame_GameSelection_Init();
		return;
	}
	UiInitList_clear();
	selgame_enteringGame = false;
	selgame_endMenu = true;
}

void selgame_Diff_Focus(size_t value)
{
	switch (vecSelGameDlgItems[value]->m_value) {
	case DIFF_NORMAL:
		CopyUtf8(selgame_Label, _("Normal"), sizeof(selgame_Label));
		CopyUtf8(selgame_Description, _("Normal Difficulty\nThis is where a starting character should begin the quest to defeat Diablo."), sizeof(selgame_Description));
		break;
	case DIFF_NIGHTMARE:
		CopyUtf8(selgame_Label, _("Nightmare"), sizeof(selgame_Label));
		CopyUtf8(selgame_Description, _("Nightmare Difficulty\nThe denizens of the Labyrinth have been bolstered and will prove to be a greater challenge. This is recommended for experienced characters only."), sizeof(selgame_Description));
		break;
	case DIFF_HELL:
		CopyUtf8(selgame_Label, _("Hell"), sizeof(selgame_Label));
		CopyUtf8(selgame_Description, _("Hell Difficulty\nThe most powerful of the underworld's creatures lurk at the gateway into Hell. Only the most experienced characters should venture in this realm."), sizeof(selgame_Description));
		break;
	}
#ifdef __3DS__
	CopyUtf8(selgame_Description, WordWrapString(selgame_Description, DESCRIPTION_WIDTH, GameFont12, 1, CtrTextScale::TopScreen), sizeof(selgame_Description));
#else
	CopyUtf8(selgame_Description, WordWrapString(selgame_Description, DESCRIPTION_WIDTH), sizeof(selgame_Description));
#endif
}

bool IsDifficultyAllowed(int value)
{
	if (value == 0 || (value == 1 && heroLevel >= 20) || (value == 2 && heroLevel >= 30)) {
		return true;
	}

	selgame_Free();

	if (value == 1)
		UiSelOkDialog(title, _("Your character must reach level 20 before you can enter a multiplayer game of Nightmare difficulty.").data(), false);
	if (value == 2)
		UiSelOkDialog(title, _("Your character must reach level 30 before you can enter a multiplayer game of Hell difficulty.").data(), false);

	selgame_Init();

	return false;
}

void selgame_Diff_Select(size_t value)
{
	if (selhero_isMultiPlayer && !IsDifficultyAllowed(vecSelGameDlgItems[value]->m_value)) {
		selgame_GameSelection_Select(selgame_selectedGame);
		return;
	}

	nDifficulty = (_difficulty)vecSelGameDlgItems[value]->m_value;

	if (!selhero_isMultiPlayer) {
		// This is part of a dangerous hack to enable difficulty selection in single-player.
		// FIXME: Dialogs should not refer to each other's variables.

		// We're in the selhero loop instead of the selgame one.
		// Free the selgame data and flag the end of the selhero loop.
		selhero_endMenu = true;

		// We only call FreeVectors because ArtBackground.Unload()
		// will be called by selheroFree().
		selgame_FreeVectors();

		// We must clear the InitList because selhero's loop will perform
		// one more iteration after this function exits.
		UiInitList_clear();

		return;
	}

	selgame_GameSpeedSelection();
}

void selgame_Diff_Esc()
{
	if (!selhero_isMultiPlayer) {
		selgame_Free();

		selhero_Init();
		selhero_List_Init();
		return;
	}

	if (provider == SELCONN_LOOPBACK) {
		selgame_GameSelection_Esc();
		return;
	}

	HighlightedItem = 0;
	selgame_GameSelection_Init();
}

void selgame_GameSpeedSelection()
{
	gfnHeroInfo(UpdateHeroLevel);

	selgame_FreeVectors();

	UiAddBackground(&vecSelGameDialog, false);
#ifndef __3DS__
	UiAddLogo(&vecSelGameDialog);
#endif

	const Point uiPosition = GetUIRectangle().position;

#ifdef __3DS__
	const SDL_Rect rect1 = { (Sint16)(uiPosition.x + 20), 15, 600, 32 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Create Game").data(), rect1, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	const SDL_Rect rect3 = { (Sint16)(uiPosition.x + 50), 65, DESCRIPTION_WIDTH, 160 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(selgame_Description, rect3, UiFlags::AlignCenter | UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 18));

	const SDL_Rect rect4 = { (Sint16)(uiPosition.x + 20), 248, 600, 26 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Select Game Speed").data(), rect4, UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiSilver, 3));

	vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Normal"), 20));
	vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Fast"), 30));
	vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Faster"), 40));
	vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Fastest"), 50));

	vecSelGameDialog.push_back(std::make_unique<UiList>(vecSelGameDlgItems, vecSelGameDlgItems.size(), uiPosition.x + 20, 240 + (240 - 4 * 34) / 2, 600, 34, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize24 | UiFlags::ColorUiGold));

	UiInitList(selgame_Speed_Focus, selgame_Speed_Select, selgame_Speed_Esc, vecSelGameDialog, true);
#else
	const SDL_Rect rect1 = { (Sint16)(uiPosition.x + 24), (Sint16)(uiPosition.y + 161), 590, 35 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Create Game").data(), rect1, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	const SDL_Rect rect2 = { (Sint16)(uiPosition.x + 34), (Sint16)(uiPosition.y + 211), 205, 33 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(selgame_Label, rect2, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	const SDL_Rect rect3 = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 256), DESCRIPTION_WIDTH, 192 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(selgame_Description, rect3, UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 16));

	const SDL_Rect rect4 = { (Sint16)(uiPosition.x + 299), (Sint16)(uiPosition.y + 211), 295, 35 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Select Game Speed").data(), rect4, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Normal"), 20));
	vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Fast"), 30));
	vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Faster"), 40));
	vecSelGameDlgItems.push_back(std::make_unique<UiListItem>(_("Fastest"), 50));

	vecSelGameDialog.push_back(std::make_unique<UiList>(vecSelGameDlgItems, vecSelGameDlgItems.size(), uiPosition.x + 300, (uiPosition.y + 279), 295, 26, UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiGold));

	const SDL_Rect rect5 = { (Sint16)(uiPosition.x + 299), (Sint16)(uiPosition.y + 427), 140, 35 };
	vecSelGameDialog.push_back(std::make_unique<UiArtTextButton>(_("OK"), &UiFocusNavigationSelect, rect5, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

	const SDL_Rect rect6 = { (Sint16)(uiPosition.x + 449), (Sint16)(uiPosition.y + 427), 140, 35 };
	vecSelGameDialog.push_back(std::make_unique<UiArtTextButton>(_("CANCEL"), &UiFocusNavigationEsc, rect6, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

	UiInitList(selgame_Speed_Focus, selgame_Speed_Select, selgame_Speed_Esc, vecSelGameDialog, true);
#endif
}

void selgame_Speed_Focus(size_t value)
{
	switch (vecSelGameDlgItems[value]->m_value) {
	case 20:
		CopyUtf8(selgame_Label, _("Normal"), sizeof(selgame_Label));
		CopyUtf8(selgame_Description, _("Normal Speed\nThis is where a starting character should begin the quest to defeat Diablo."), sizeof(selgame_Description));
		break;
	case 30:
		CopyUtf8(selgame_Label, _("Fast"), sizeof(selgame_Label));
		CopyUtf8(selgame_Description, _("Fast Speed\nThe denizens of the Labyrinth have been hastened and will prove to be a greater challenge. This is recommended for experienced characters only."), sizeof(selgame_Description));
		break;
	case 40:
		CopyUtf8(selgame_Label, _("Faster"), sizeof(selgame_Label));
		CopyUtf8(selgame_Description, _("Faster Speed\nMost monsters of the dungeon will seek you out quicker than ever before. Only an experienced champion should try their luck at this speed."), sizeof(selgame_Description));
		break;
	case 50:
		CopyUtf8(selgame_Label, _("Fastest"), sizeof(selgame_Label));
		CopyUtf8(selgame_Description, _("Fastest Speed\nThe minions of the underworld will rush to attack without hesitation. Only a true speed demon should enter at this pace."), sizeof(selgame_Description));
		break;
	}
#ifdef __3DS__
	CopyUtf8(selgame_Description, WordWrapString(selgame_Description, DESCRIPTION_WIDTH, GameFont12, 1, CtrTextScale::TopScreen), sizeof(selgame_Description));
#else
	CopyUtf8(selgame_Description, WordWrapString(selgame_Description, DESCRIPTION_WIDTH), sizeof(selgame_Description));
#endif
}

void selgame_Speed_Esc()
{
	selgame_GameSelection_Select(selgame_selectedGame);
}

void selgame_Speed_Select(size_t value)
{
	nTickRate = vecSelGameDlgItems[value]->m_value;

	if (provider == SELCONN_LOOPBACK || selgame_selectedGame == 1 || (provider == SELCONN_ZT && selgame_selectedGame == 0)) {
		selgame_Password[0] = '\0';
		selgame_Password_Select(0);
		return;
	}

	selgame_Password_Init(0);
}

void selgame_Password_Init(size_t /*value*/)
{
	memset(&selgame_Password, 0, sizeof(selgame_Password));

	selgame_FreeVectors();

	UiAddBackground(&vecSelGameDialog, false);
#ifndef __3DS__
	UiAddLogo(&vecSelGameDialog);
#endif

	const Point uiPosition = GetUIRectangle().position;

#ifdef __3DS__
	const SDL_Rect rect1 = { (Sint16)(uiPosition.x + 20), 15, 600, 32 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_(ConnectionNames[provider]).data(), rect1, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	const SDL_Rect rect3 = { (Sint16)(uiPosition.x + 50), 65, DESCRIPTION_WIDTH, 160 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(selgame_Description, rect3, UiFlags::AlignCenter | UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 18));

	const SDL_Rect rect4 = { (Sint16)(uiPosition.x + 20), 248, 600, 26 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Enter Password").data(), rect4, UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiSilver, 3));

	// Allow password to be empty only when joining games
	const bool allowEmpty = selgame_selectedGame == 2;
	const SDL_Rect rect5 = { (Sint16)(uiPosition.x + 48), 310, 544, 33 };
	vecSelGameDialog.push_back(std::make_unique<UiEdit>(_("Enter Password"), selgame_Password, 15, allowEmpty, rect5, UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiGold));
#else
	const SDL_Rect rect1 = { (Sint16)(uiPosition.x + 24), (Sint16)(uiPosition.y + 161), 590, 35 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_(ConnectionNames[provider]).data(), rect1, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	const SDL_Rect rect2 = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 211), 205, 192 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Description:").data(), rect2, UiFlags::FontSize24 | UiFlags::ColorUiSilver));

	const SDL_Rect rect3 = { (Sint16)(uiPosition.x + 35), (Sint16)(uiPosition.y + 256), DESCRIPTION_WIDTH, 192 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(selgame_Description, rect3, UiFlags::FontSize12 | UiFlags::ColorUiSilverDark, 1, 16));

	const SDL_Rect rect4 = { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 211), 285, 33 };
	vecSelGameDialog.push_back(std::make_unique<UiArtText>(_("Enter Password").data(), rect4, UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver, 3));

	// Allow password to be empty only when joining games
	const bool allowEmpty = selgame_selectedGame == 2;
	const SDL_Rect rect5 = { (Sint16)(uiPosition.x + 305), (Sint16)(uiPosition.y + 314), 285, 33 };
	vecSelGameDialog.push_back(std::make_unique<UiEdit>(_("Enter Password"), selgame_Password, 15, allowEmpty, rect5, UiFlags::FontSize24 | UiFlags::ColorUiGold));

	const SDL_Rect rect6 = { (Sint16)(uiPosition.x + 299), (Sint16)(uiPosition.y + 427), 140, 35 };
	vecSelGameDialog.push_back(std::make_unique<UiArtTextButton>(_("OK"), &UiFocusNavigationSelect, rect6, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));

	const SDL_Rect rect7 = { (Sint16)(uiPosition.x + 449), (Sint16)(uiPosition.y + 427), 140, 35 };
	vecSelGameDialog.push_back(std::make_unique<UiArtTextButton>(_("CANCEL"), &UiFocusNavigationEsc, rect7, UiFlags::AlignCenter | UiFlags::VerticalCenter | UiFlags::FontSize30 | UiFlags::ColorUiGold));
#endif

	UiInitList(nullptr, selgame_Password_Select, selgame_Password_Esc, vecSelGameDialog);
}

static bool IsGameCompatibleWithErrorMessage(const GameData &data)
{
	if (IsGameCompatible(data))
		return IsDifficultyAllowed(data.nDifficulty);

	selgame_Free();

	const std::string errorMessage = GetErrorMessageIncompatibility(data);
	UiSelOkDialog(title, errorMessage.c_str(), false);

	selgame_Init();

	return false;
}

void selgame_Password_Select(size_t /*value*/)
{
	char *gamePassword = nullptr;
	if (selgame_selectedGame == 0 && provider != SELCONN_ZT)
		gamePassword = selgame_Password;
	if ((selgame_selectedGame == 2 || (selgame_selectedGame > 2 && provider == SELCONN_ONLINE)) && strlen(selgame_Password) > 0)
		gamePassword = selgame_Password;

	// If there is an error, the error message won't necessarily be set.
	// Clear the error so that we display "Unknown network error"
	// instead of an arbitrary message in that case.
	SDL_ClearError();

	if (selgame_selectedGame > 1) {
		bool allowJoin = true;
		if (selgame_selectedGame > 2)
			allowJoin = IsGameCompatible(Gamelist[selgame_selectedGame - 3].gameData);
		if (provider == SELCONN_ZT) {
			if (selgame_selectedGame == 2) {
				if (strlen(selgame_Ip) == 4 && isdigit(static_cast<unsigned char>(selgame_Ip[0])) && isdigit(static_cast<unsigned char>(selgame_Ip[1]))
				    && isdigit(static_cast<unsigned char>(selgame_Ip[2])) && isdigit(static_cast<unsigned char>(selgame_Ip[3]))) {
					char temp[128];
					snprintf(temp, sizeof(temp), "PR%s", selgame_Ip);
					CopyUtf8(selgame_Ip, temp, sizeof(selgame_Ip));
				}
			}
			strcpy(GetOptions().Network.szPreviousZTGame, selgame_Ip);
			bool isPublic = (selgame_selectedGame > 2) || (SDL_strncasecmp(selgame_Ip, "Public_", 7) == 0);
			DvlNet_SetGamePrivacy(isPublic);
		} else if (provider != SELCONN_ONLINE) {
			strcpy(GetOptions().Network.szPreviousHost, selgame_Ip);
		}
#ifdef __3DS__
		if (allowJoin) pfile_show_pending_hellfire_intro(gSaveNumber);
#endif
		if (allowJoin && RunNetworkOperation([&] { return SNetJoinGame(selgame_Ip, gamePassword, gdwPlayerId); })) {
			if (!IsGameCompatibleWithErrorMessage(*m_game_data)) {
				InitGameInfo();
				selgame_GameSelection_Select(1);
				return;
			}

			UiInitList_clear();
			selgame_endMenu = true;
		} else {
#ifdef __3DS__
			if (allowJoin && provider == SELCONN_TCP && DvlNet_JoinRequiresPassword()) {
				InitGameInfo();
				selgame_Password_Init(selgame_selectedGame);
				return;
			}
#endif
			// Preserve the transport error before UI/asset cleanup can change SDL state.
			std::string error;
			if (!allowJoin)
				error = GetErrorMessageIncompatibility(Gamelist[selgame_selectedGame - 3].gameData);
			else
				error = SDL_GetError();
			if (error.empty())
				error = _("Unknown network error");
#if defined(__3DS__) && !defined(DISABLE_ZERO_TIER)
			CtrZeroTierLogStage(error.c_str(), provider);
#endif
			InitGameInfo();
			selgame_Free();
			UiSelOkDialog(_("Multi Player Game").data(), error.c_str(), false);
			selgame_Init();
			if (selgame_selectedGame == 2)
				selgame_GameSelection_Select(2);
			else
				UiInitGameSelectionList("");
		}
		return;
	}

	m_game_data->nDifficulty = nDifficulty;
	m_game_data->nTickRate = nTickRate;
	m_game_data->bRunInTown = *GetOptions().Gameplay.runInTown ? 1 : 0;
	m_game_data->bTheoQuest = *GetOptions().Gameplay.theoQuest ? 1 : 0;
	m_game_data->bCowQuest = *GetOptions().Gameplay.cowQuest ? 1 : 0;

	GameData gameInitInfo = *m_game_data;
	SwapGameDataLE(gameInitInfo);
	const char *gameName = nullptr;
	std::string generatedName;
	if (provider == SELCONN_ZT) {
		bool isPublic = (selgame_selectedGame == 1);
		generatedName = isPublic ? GeneratePublicGameName() : GeneratePrivateGameId();
		gameName = generatedName.c_str();
		DvlNet_SetGamePrivacy(isPublic);
	}
#ifdef __3DS__
	pfile_show_pending_hellfire_intro(gSaveNumber);
#endif
	net::OpenHellsgateWorldNext(provider == SELCONN_ONLINE && CreatingWorld);
	const bool created = RunNetworkOperation([&] { return SNetCreateGame(gameName, gamePassword, reinterpret_cast<char *>(&gameInitInfo), sizeof(gameInitInfo), gdwPlayerId); });
	net::OpenHellsgateWorldNext(false);
	if (created) {
		UiInitList_clear();
		selgame_endMenu = true;
	} else {
		selgame_Free();
		std::string error = SDL_GetError();
		if (error.empty())
			error = _("Unknown network error");
		UiSelOkDialog(_("Multi Player Game").data(), error.c_str(), false);
		selgame_Init();
		selgame_GameSpeedSelection();
	}
}

void selgame_Password_Esc()
{
	if (selgame_selectedGame == 2)
		selgame_GameSelection_Select(2);
	else if (selgame_selectedGame > 2)
		selgame_GameSelection_Init();
	else
		selgame_GameSpeedSelection();
}

void RefreshGameList()
{
	if (selgame_enteringGame)
		return;

	const uint32_t currentTime = SDL_GetTicks();

	if ((lastPublicGameRequest == 0 || currentTime - lastPublicGameRequest > 5000) && DvlNet_SendInfoRequest()) {
		lastPublicGameRequest = currentTime;
		lastPublicGameUpdate = currentTime - 3000; // Give 2 sec for responses, but don't wait 5
		if (firstPublicGameInfoRequestSend == 0)
			firstPublicGameInfoRequestSend = currentTime;
	}

	if (lastPublicGameUpdate == 0 || currentTime - lastPublicGameUpdate > 5000) {
		const int gameIndex = vecSelGameDlgItems[HighlightedItem]->m_value - 3;
		const std::string gameSearch = gameIndex >= 0 ? GameKey(Gamelist[gameIndex]) : std::string {};
		std::vector<GameInfo> gamelist = DvlNet_GetGamelist();
		// Go to the first room as soon as there is one, instead of staying on "Back".
		if (provider == SELCONN_ONLINE && Gamelist.empty() && !gamelist.empty())
			HighlightedItem = 0;
		Gamelist.clear();
		for (unsigned i = 0; i < gamelist.size(); i++) {
			if (IsPrivateGameId(gamelist[i].name))
				continue;
			Gamelist.push_back(gamelist[i]);
		}
		UiInitGameSelectionList(gameSearch);
		lastPublicGameUpdate = currentTime;
	}
}

bool UiSelectGame(GameData *gameData, int *playerId)
{
	firstPublicGameInfoRequestSend = 0;
	lastPublicGameRequest = lastPublicGameUpdate = 0;
	publicGameSearchStart = SDL_GetTicks();
	gdwPlayerId = playerId;
	m_game_data = gameData;
	selgame_Init();
	HighlightedItem = 0;
	Gamelist.clear();
	ShowingRooms = false;
	net::SetHellsgateFilter({});
	selgame_GameSelection_Init();

	selgame_endMenu = false;

	DvlNet_ClearPassword();
	DvlNet_ClearGamelist();

	while (!selgame_endMenu) {
		UiClearScreen();
		UiPollAndRender();
		if (provider == SELCONN_ONLINE && !selgame_enteringGame)
			DvlNet_ProcessNetworkPackets();
		if (HasGameList())
			RefreshGameList();
#ifdef __3DS__
		// Both transports share the music decoder. Yield in LAN menus too,
		// especially when presentation is not blocking on vertical sync.
		SDL_Delay(25);
#endif
	}
	selgame_Free();

	return selgame_enteringGame;
}
} // namespace devilution
