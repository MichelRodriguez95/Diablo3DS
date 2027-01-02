#include "dvlnet/hellsgate_client.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <istream>
#include <utility>

#include <asio/streambuf.hpp>

#ifdef USE_SDL3
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_timer.h>
#else
#include <SDL.h>
#endif

#include "dvlnet/sha256.hpp"
#include "utils/format.hpp"
#include "utils/language.h"
#include "utils/log.hpp"
#include "utils/paths.h"
#include "utils/str_cat.hpp"
#ifdef __3DS__
#include "platform/ctr/network_progress.hpp"
#include "platform/ctr/sockets.hpp"
#endif

namespace devilution::net {

namespace {

constexpr uint16_t DefaultPort = 6113;
constexpr uint32_t RequestTimeout = 12000;
constexpr size_t TokenLength = 16;
constexpr size_t MaxAnswerSize = 64 * 1024;

std::string RoomFilter;
std::string ListError;
bool ListReceived = false;

/** The 3DS socket headers do not allow an endpoint inside std::optional. */
bool ParseAddress(std::string_view text, asio::ip::tcp::endpoint &endpoint)
{
	uint16_t port = DefaultPort;
	if (const size_t colon = text.find(':'); colon != std::string_view::npos) {
		const std::string_view digits = text.substr(colon + 1);
		const auto result = std::from_chars(digits.data(), digits.data() + digits.size(), port);
		if (result.ec != std::errc {} || result.ptr != digits.data() + digits.size() || port == 0)
			return false;
		text = text.substr(0, colon);
	}
	asio::error_code error;
	const asio::ip::address_v4 address = asio::ip::make_address_v4(std::string(text), error);
	if (error || address.is_unspecified())
		return false;
	endpoint = asio::ip::tcp::endpoint { address, port };
	return true;
}

std::vector<std::string> SplitFields(std::string_view line, char separator)
{
	std::vector<std::string> fields;
	while (true) {
		const size_t end = line.find(separator);
		fields.emplace_back(line.substr(0, end));
		if (end == std::string_view::npos)
			return fields;
		line.remove_prefix(end + 1);
	}
}

/** Fields are separated by tabs and every message is one line. */
std::string Sanitize(std::string_view text)
{
	std::string result { text };
	std::erase_if(result, [](char c) { return static_cast<unsigned char>(c) < ' '; });
	return result;
}

/** @brief Converts the data of a game. Nothing if it comes from a version with another format. */
std::optional<GameData> ParseGameData(std::string_view hex)
{
	GameData gameData;
	if (hex.size() != sizeof(gameData) * 2)
		return std::nullopt;
	unsigned char bytes[sizeof(gameData)];
	for (size_t i = 0; i < sizeof(gameData); i++) {
		const char *digits = hex.data() + i * 2;
		if (std::from_chars(digits, digits + 2, bytes[i], 16).ptr != digits + 2)
			return std::nullopt;
	}
	std::memcpy(&gameData, bytes, sizeof(gameData));
	SwapGameDataLE(gameData);
	return gameData;
}

std::string DescribeRefusal(std::string_view code, std::string_view webPort)
{
	if (code == "TOKEN") {
		const std::string &address = CurrentHellsgateServer().address;
		return FormatRuntime(_("The server does not recognize your token. Copy it from your account at http://{:s}:{:s}"),
		    address.substr(0, address.find(':')), webPort);
	}
	if (code == "PENDIENTE") return std::string(_("An administrator has not approved your account yet."));
	if (code == "BLOQUEADO") return std::string(_("An administrator has blocked your account."));
	if (code == "ESPERA") return std::string(_("Too many failed attempts. Wait five minutes and try again."));
	if (code == "SALA") return std::string(_("That room no longer exists."));
	if (code == "CLAVE") return std::string(_("The room password is not correct."));
	if (code == "COMPLETA") return std::string(_("The room is full."));
	if (code == "LLENO") return std::string(_("The server does not accept more rooms."));
	return FormatRuntime(_("The server refused the request ({:s})."), code);
}

} // namespace

/** One connection to the server: reads its challenge, sends a signed command and receives the answer. */
class HellsgateRequest : public std::enable_shared_from_this<HellsgateRequest> {
public:
	/** @param untilClosed The answer has several lines and ends when the server hangs up. */
	HellsgateRequest(asio::io_context &ioc, std::string command, bool untilClosed)
	    : socket(ioc)
	    , command_(std::move(command))
	    , untilClosed_(untilClosed)
	{
	}

	void Start()
	{
		started_ = SDL_GetTicks();
		asio::ip::tcp::endpoint endpoint;
		if (!ParseAddress(CurrentHellsgateServer().address, endpoint)) {
			Finish(_("The server address is not valid."));
			return;
		}
		socket.async_connect(endpoint, [self = shared_from_this()](asio::error_code error) {
			if (self->done)
				return;
#ifdef __3DS__
			// An immediate failure may come from the system's non-blocking connect: try a plain one on a new socket.
			if (error && SDL_GetTicks() - self->started_ < 2000) {
				self->firstConnectError_ = error.value();
				// Kept on the SD card: the cause is still unknown, and the plain connect below hides it.
				if (FILE *file = std::fopen((paths::PrefPath() + "online.txt").c_str(), "w"); file != nullptr) {
					std::fprintf(file, "async_connect %d %s after %u ms\n", error.value(), error.message().c_str(), static_cast<unsigned>(SDL_GetTicks() - self->started_));
					std::fclose(file);
				}
				asio::error_code ignored;
				self->socket.close(ignored);
				asio::ip::tcp::endpoint endpoint; // the 3DS headers do not allow capturing it
				ParseAddress(CurrentHellsgateServer().address, endpoint);
				self->socket.open(endpoint.protocol(), error);
				if (!error)
					self->socket.connect(endpoint, error);
			}
#endif
			if (!self->Failed(error))
				self->Connected();
		});
	}

	/** Gives up if the server takes too long. */
	void CheckTimeout()
	{
		if (!done && SDL_GetTicks() - started_ >= RequestTimeout)
			Finish(StrCat(_("The server does not respond."), "\n", Details({})));
	}

	void Cancel()
	{
		done = true;
		asio::error_code ignored;
		socket.close(ignored);
	}

	asio::ip::tcp::socket socket;
	bool done = false;
	/** Translated. Empty if everything went well. */
	std::string error;
	std::vector<std::string> lines;

private:
	void Finish(std::string_view message)
	{
		error = message;
		LogVerbose("Hellsgate: {}", error);
		Cancel();
	}

	/** Short technical data for the error dialogs, to find out the cause without a debugger. */
	std::string Details(const asio::error_code &code) const
	{
		std::string details = StrCat(CurrentHellsgateServer().address, " [", step_);
		if (firstConnectError_ != 0)
			details += StrCat(" ", firstConnectError_, "/");
		if (code)
			details += StrCat(" ", code.value());
		details += "]";
#ifdef __3DS__
		const std::string localAddress = n3ds_localAddress();
		details += StrCat(" 3DS: ", localAddress.empty() ? "-" : localAddress);
#endif
		return details;
	}

	void Connected()
	{
		step_ = "greeting";
		asio::async_read_until(socket, input_, '\n', [self = shared_from_this()](const asio::error_code &readError, size_t) {
			if (!self->Failed(readError))
				self->SendCommand();
		});
	}

	bool Failed(const asio::error_code &code)
	{
		if (done)
			return true; // cancelled
		if (code)
			Finish(StrCat(_("Unable to connect to the server."), "\n", Details(code)));
		return done;
	}

	std::string TakeLine()
	{
		std::istream stream(&input_);
		std::string line;
		std::getline(stream, line);
		return line;
	}

	void SendCommand()
	{
		const std::vector<std::string> greeting = SplitFields(TakeLine(), ' ');
		if (greeting.size() == 2 && greeting[0] == "ERR") {
			Finish(DescribeRefusal(greeting[1], ""));
			return;
		}
		if (greeting.size() != 4 || greeting[0] != "HELLSGATE") {
			Finish(_("This is not a Hellsgate server."));
			return;
		}
		if (greeting[1] != "1") {
			Finish(_("The server uses another version. Update the game or the server."));
			return;
		}
		webPort_ = greeting[3];
		const std::string &token = CurrentHellsgateServer().token;
		if (token.size() != TokenLength) {
			Finish(DescribeRefusal("TOKEN", webPort_));
			return;
		}
		// The token itself never travels: only proof of having it, valid for this command and connection.
		step_ = "answer";
		output_ = StrCat(token.substr(0, 4), " ", HmacSha256Hex(token, StrCat(greeting[2], "\n", command_)), " ", command_, "\n");
		asio::async_write(socket, asio::buffer(output_), [self = shared_from_this()](const asio::error_code &writeError, size_t) {
			if (!self->Failed(writeError))
				self->ReadAnswer();
		});
	}

	void ReadAnswer()
	{
		asio::async_read_until(socket, input_, '\n', [self = shared_from_this()](const asio::error_code &readError, size_t) {
			if (self->Failed(readError))
				return;
			self->lines.push_back(self->TakeLine());
			const std::string &status = self->lines.front();
			if (status.starts_with("ERR ")) {
				self->Finish(DescribeRefusal(std::string_view(status).substr(4), self->webPort_));
			} else if (status != "OK" && !status.starts_with("OK\t")) {
				self->Finish(_("This is not a Hellsgate server."));
			} else if (self->untilClosed_) {
				self->ReadRest();
			} else {
				self->done = true; // whoever asked takes the socket
			}
		});
	}

	void ReadRest()
	{
		asio::async_read(socket, input_, [self = shared_from_this()](const asio::error_code &readError, size_t) {
			if (self->done)
				return;
			if (readError != asio::error::eof) {
				self->Failed(readError ? readError : asio::error::message_size);
				return;
			}
			while (self->input_.size() > 0)
				self->lines.push_back(self->TakeLine());
			self->Cancel();
		});
	}

	std::string command_;
	bool untilClosed_;
	/** What was being waited for, shown with connection errors. */
	std::string_view step_ = "connect";
	int firstConnectError_ = 0;
	uint32_t started_ = 0;
	std::string webPort_;
	std::string output_;
	asio::streambuf input_ { MaxAnswerSize };
};

namespace {

void WaitForRequest(asio::io_context &ioc, HellsgateRequest &request)
{
	request.Start();
	while (!request.done) {
		ioc.restart();
		ioc.poll();
		request.CheckTimeout();
#ifdef __3DS__
		CtrPumpNetworkProgress();
#endif
		SDL_Delay(5);
	}
}

} // namespace

HellsgateServer &CurrentHellsgateServer()
{
	static HellsgateServer server;
	return server;
}

bool IsHellsgateAddress(std::string_view address)
{
	asio::ip::tcp::endpoint endpoint;
	return ParseAddress(address, endpoint);
}

std::string NormalizeHellsgateToken(std::string_view text)
{
	std::string token;
	for (char c : text) {
		if (c >= 'a' && c <= 'z')
			c = static_cast<char>(c - 'a' + 'A');
		if (c == 'O') c = '0';
		if (c == 'I' || c == 'L') c = '1';
		if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z' && c != 'U'))
			token += c;
		else if (c != '-' && c != ' ')
			return {};
	}
	return token.size() == TokenLength ? token : std::string {};
}

std::string FormatHellsgateToken(std::string_view token)
{
	std::string result;
	for (size_t i = 0; i < token.size(); i++) {
		if (i != 0 && i % 4 == 0)
			result += '-';
		result += token[i];
	}
	return result;
}

HellsgateWelcome CheckHellsgateServer()
{
	asio::io_context ioc;
	const auto request = std::make_shared<HellsgateRequest>(ioc, "HOLA", false);
	WaitForRequest(ioc, *request);
	HellsgateWelcome welcome;
	welcome.error = request->error;
	if (welcome.error.empty()) {
		const std::vector<std::string> fields = SplitFields(request->lines.front(), '\t');
		if (fields.size() == 3) {
			welcome.serverName = fields[1];
			welcome.userName = fields[2];
		}
	}
	return welcome;
}

void SetHellsgateFilter(std::string_view filter)
{
	RoomFilter = Sanitize(filter);
}

std::string_view HellsgateFilter()
{
	return RoomFilter;
}

const std::string &HellsgateListError()
{
	return ListError;
}

bool HellsgateListReceived()
{
	return ListReceived;
}

hellsgate_client::hellsgate_client()
{
	clear_password();
}

hellsgate_client::~hellsgate_client()
{
	clear_gamelist();
}

int hellsgate_client::create(std::string_view /*name*/)
{
	isCreator_ = true;
	return EnterRoom(StrCat("CREAR\t", Sanitize(roomPassword_)));
}

int hellsgate_client::join(std::string_view roomId)
{
	isCreator_ = false;
	return EnterRoom(StrCat("ENTRAR\t", Sanitize(roomId), "\t", Sanitize(roomPassword_)));
}

int hellsgate_client::EnterRoom(std::string command)
{
	clear_gamelist();
	const auto request = std::make_shared<HellsgateRequest>(ioc, std::move(command), false);
	WaitForRequest(ioc, *request);
	std::string error = request->error;
	if (error.empty()) {
		const std::vector<std::string> fields = SplitFields(request->lines.front(), '\t');
		if (fields.size() != 3)
			error = _("This is not a Hellsgate server.");
		else if (!isCreator_ && !ParseGameData(fields[2]))
			error = _("The room was created with another version of the game.");
		else
			GameName = fields[1];
	}
	if (!error.empty()) {
		request->Cancel();
		SDL_SetError("%s", error.c_str());
		return -1;
	}
	sock = std::move(request->socket);
	return JoinConnected();
}

void hellsgate_client::setup_password(std::string password)
{
	// The server checks it. Packets are not encrypted with it, because the server has to read where they go.
	roomPassword_ = std::move(password);
	tcp_client::clear_password();
}

void hellsgate_client::clear_password()
{
	roomPassword_.clear();
	tcp_client::clear_password();
}

void hellsgate_client::process_network_packets()
{
	if (listRequest_ != nullptr)
		UpdateRoomList();
	tcp_client::process_network_packets();
}

bool hellsgate_client::send_info_request()
{
	if (listRequest_ != nullptr)
		return false;
	listRequest_ = std::make_shared<HellsgateRequest>(lobbyIoc_, StrCat("LISTA\t", RoomFilter), true);
	listRequest_->Start();
	return true;
}

void hellsgate_client::clear_gamelist()
{
	if (listRequest_ != nullptr) {
		listRequest_->Cancel();
		listRequest_ = nullptr;
		lobbyIoc_.restart();
		lobbyIoc_.poll(); // runs the cancelled handlers
	}
	rooms_.clear();
	ListError.clear();
	ListReceived = false;
}

void hellsgate_client::UpdateRoomList()
{
	lobbyIoc_.restart();
	lobbyIoc_.poll();
	listRequest_->CheckTimeout();
	if (!listRequest_->done)
		return;
	const std::shared_ptr<HellsgateRequest> request = std::exchange(listRequest_, nullptr);
	ListReceived = true;
	ListError = request->error;
	rooms_.clear();
	if (!ListError.empty())
		return;
	for (size_t i = 1; i < request->lines.size(); i++) {
		const std::vector<std::string> fields = SplitFields(request->lines[i], '\t');
		if (fields.size() != 5)
			continue;
		GameInfo room {};
		room.id = fields[0];
		room.isLocked = fields[1] == "1";
		room.players = SplitFields(fields[4], ',');
		room.name = StrCat(room.id, "  ", fields[2], "  ", room.players.size(), "/", MAX_PLRS);
		if (room.isLocked)
			room.name += StrCat("  (", _("password"), ")");
		// Rooms of incompatible versions are listed with empty data, so that the menu can explain it.
		room.gameData = ParseGameData(fields[3]).value_or(GameData {});
		rooms_.push_back(std::move(room));
	}
}

std::vector<GameInfo> hellsgate_client::get_gamelist()
{
	return rooms_;
}

std::string hellsgate_client::make_default_gamename()
{
	return {};
}

} // namespace devilution::net
