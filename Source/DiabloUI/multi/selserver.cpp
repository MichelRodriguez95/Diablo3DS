#include "DiabloUI/multi/selserver.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <SDL.h>

#include "DiabloUI/diabloui.h"
#include "DiabloUI/ui_flags.hpp"
#include "DiabloUI/ui_item.h"
#include "controls/input.h"
#include "dvlnet/hellsgate_client.h"
#include "engine/render/text_render.hpp"
#include "options.h"
#include "platform/ctr/keyboard.h"
#include "platform/ctr/network_progress.hpp"
#include "utils/format.hpp"
#include "utils/language.h"
#include "utils/str_cat.hpp"
#include "utils/ui_fwd.h"

namespace devilution {
namespace {

std::vector<std::unique_ptr<UiItemBase>> ServerDialog;
std::vector<std::unique_ptr<UiListItem>> ServerItems;
std::optional<int> ServerChoice;
uint32_t LastProgressFrame;

void AddHeader(const char *title, const std::string &text)
{
	UiLoadBlackBackground();
	UiAddBackground(&ServerDialog, false);
	ServerDialog.push_back(std::make_unique<UiArtText>(title, MakeSdlRect(24, 24, 592, 36), UiFlags::AlignCenter | UiFlags::FontSize30 | UiFlags::ColorUiSilver));
	ServerDialog.push_back(std::make_unique<UiArtText>(text.c_str(), MakeSdlRect(50, 85, 540, 140), UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::ColorUiSilver, 1, 26));
}

void FreeDialog()
{
	UiInitList_clear();
	ArtBackground = std::nullopt;
	ServerDialog.clear();
	ServerItems.clear();
}

std::string Wrap(std::string_view text)
{
	return WordWrapString(text, 540, GameFont24, 1, CtrTextScale::TopScreen);
}

/** @return Index of the chosen entry, or -1 to go back. */
int ShowList(const std::string &title, std::string_view text, const std::vector<std::string> &entries)
{
	const std::string wrapped = Wrap(text);
	AddHeader(title.c_str(), wrapped);
	for (size_t i = 0; i < entries.size(); i++)
		ServerItems.push_back(std::make_unique<UiListItem>(std::string_view(entries[i]), static_cast<int>(i)));
	ServerItems.push_back(std::make_unique<UiListItem>(_("Back"), -1));
	constexpr int ItemHeight = 30;
	const int height = static_cast<int>(ServerItems.size()) * ItemHeight;
	ServerDialog.push_back(std::make_unique<UiList>(ServerItems, ServerItems.size(), 20, 240 + (240 - height) / 2, 600, ItemHeight, UiFlags::AlignCenter | UiFlags::FontSize24 | UiFlags::VerticalCenter | UiFlags::ColorUiGold));
	UiInitList(
	    nullptr, [](size_t index) { ServerChoice = ServerItems[index]->m_value; }, []() { ServerChoice = -1; }, ServerDialog, true);

	ServerChoice = std::nullopt;
	while (!ServerChoice) {
		UiClearScreen();
		UiPollAndRender();
		SDL_Delay(5);
	}
	FreeDialog();
	return *ServerChoice;
}

void ShowMessage(std::string_view text)
{
	// UiSelOkDialog only has room for four lines.
	ShowList(std::string(_("Online")), text, {});
}

void AskToken(OnlineServer &server)
{
	const std::optional<std::string> text = ctr_vkbdTextInput(_("Your token on this server"), net::FormatHellsgateToken(server.token), 24, false);
	if (!text)
		return;
	const std::string token = net::NormalizeHellsgateToken(*text);
	if (token.empty()) {
		ShowMessage(_("That is not a token. It has 16 letters and numbers, and you can see it in your account on the server's web page."));
		return;
	}
	server.token = token;
	SaveOptions();
}

void AddServer(std::vector<OnlineServer> &servers)
{
	const std::optional<std::string> address = ctr_vkbdTextInput(_("Server IP, for example 203.0.113.5"), "", 21, true);
	if (!address)
		return;
	if (!net::IsHellsgateAddress(*address)) {
		ShowMessage(_("That address is not valid. Enter four numbers separated by dots and, if the server uses another port, a colon and the port."));
		return;
	}
	if (std::any_of(servers.begin(), servers.end(), [&](const OnlineServer &server) { return server.address == *address; })) {
		ShowMessage(_("That server is already in the list."));
		return;
	}
	servers.push_back({ *address, {} });
	SaveOptions();
	AskToken(servers.back());
}

void RenderProgress()
{
	const uint32_t now = SDL_GetTicks();
	if (now - LastProgressFrame < 100)
		return;
	LastProgressFrame = now;
	SDL_Event event;
	while (PollEvent(&event)) { /* Nothing can be chosen while connecting. */ }
	UiClearScreen();
	UiRenderItems(ServerDialog);
	UiFadeIn();
}

bool Connect(const OnlineServer &server)
{
	net::CurrentHellsgateServer() = { server.address, server.token };
	const std::string title { _("Online") };
	const std::string text = Wrap(FormatRuntime(_("Connecting to {:s}..."), server.address));
	AddHeader(title.c_str(), text);
	LastProgressFrame = SDL_GetTicks() - 100;
	CtrNetworkProgressCallback = RenderProgress;
	const net::HellsgateWelcome welcome = net::CheckHellsgateServer();
	CtrNetworkProgressCallback = nullptr;
	FreeDialog();
	if (!welcome.error.empty()) {
		ShowMessage(welcome.error);
		return false;
	}
	return true;
}

/** @return true when connected. */
bool ManageServer(std::vector<OnlineServer> &servers, size_t index)
{
	while (true) {
		OnlineServer &server = servers[index];
		const std::string token = server.token.empty() ? std::string(_("none")) : net::FormatHellsgateToken(server.token);
		const std::string text = server.token.empty()
		    ? std::string(_("You need a token. Create an account on the server's web page and copy it from there."))
		    : FormatRuntime(_("Your token: {:s}"), token);
		switch (ShowList(server.address, text, { std::string(_("Connect")), std::string(_("Change token")), std::string(_("Remove server")) })) {
		case 0:
			if (Connect(server))
				return true;
			break;
		case 1:
			AskToken(server);
			break;
		case 2:
			if (ShowList(server.address, _("Remove this server and its token from the console?"), { std::string(_("Remove server")) }) == 0) {
				servers.erase(servers.begin() + static_cast<std::ptrdiff_t>(index));
				SaveOptions();
				return false;
			}
			break;
		default:
			return false;
		}
	}
}

} // namespace

int UiOnlineMenu(const std::string &title, std::string_view text, const std::vector<std::string> &entries)
{
	return ShowList(title, text, entries);
}

bool UiSelectOnlineServer()
{
	std::vector<OnlineServer> &servers = GetOptions().Network.onlineServers;
	while (true) {
		std::vector<std::string> entries;
		for (const OnlineServer &server : servers)
			entries.push_back(server.address);
		if (servers.size() < NetworkOptions::MaxOnlineServers)
			entries.emplace_back(_("Add server"));
		const int choice = ShowList(std::string(_("Online")), _("Choose a server or add one with its IP address."), entries);
		if (choice < 0)
			return false;
		if (static_cast<size_t>(choice) >= servers.size())
			AddServer(servers);
		else if (ManageServer(servers, static_cast<size_t>(choice)))
			return true;
	}
}

} // namespace devilution
