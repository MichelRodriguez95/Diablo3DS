#include "dvlnet/tcp_client.h"

#include <exception>
#include <expected>
#include <format>
#include <functional>
#include <memory>
#include <stdexcept>
#include <system_error>

#ifdef USE_SDL3
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_timer.h>
#else
#include <SDL.h>
#endif

#include <asio/connect.hpp>
#ifdef __3DS__
#include "platform/ctr/connect.hpp"
#include "platform/ctr/network_progress.hpp"
#endif

#include "options.h"
#include "utils/language.h"
#include "utils/str_cat.hpp"
#include "utils/str_split.hpp"

namespace devilution::net {

int tcp_client::create(std::string_view addrstr)
{
	auto port = *GetOptions().Network.port;
	local_server = std::make_unique<tcp_server>(ioc, std::string(addrstr), port, *pktfty);
	return join(local_server->LocalhostSelf());
}

int tcp_client::join(std::string_view addrstr)
{
	const char *defaultPort = "6112";
	std::string_view host;
	std::string_view port = defaultPort;
	if (!addrstr.empty() && addrstr[0] == '[') {
		// Assume IPv6 address in square brackets, followed by port
		// Example: [::1]:6113
		size_t pos = addrstr.find(']', 1);
		pos = pos != std::string::npos ? pos + 1 : addrstr.length();
		host = addrstr.substr(0, pos);

		if (pos != addrstr.length()) {
			if (addrstr[pos] != ':') {
				SDL_SetError("Invalid hostname: expected colon after square brackets");
				return -1;
			}
			if (++pos != addrstr.length())
				port = addrstr.substr(pos);
		}
	} else {
		// Assume "hostname:port"
		const SplitByChar splithost(addrstr, ':');
		auto it = splithost.begin();
		if (it != splithost.end()) host = *it++;
		if (it != splithost.end()) port = *it++;

		// If there is more than one colon, assume it's just a plain IPv6 address
		if (it != splithost.end()) {
			host = addrstr;
			port = defaultPort;
		}
	}

	asio::error_code errorCode;
	const asio::ip::basic_resolver_results<asio::ip::tcp> range = resolver.resolve(host, port,
#ifdef __3DS__
	    asio::ip::tcp::resolver::numeric_host | asio::ip::tcp::resolver::numeric_service,
#endif
	    errorCode);
	if (errorCode) {
		SDL_SetError("%s", errorCode.message().c_str());
		return -1;
	}

#ifdef __3DS__
	// Keep drawing while it connects, or until the deadline.
	for (const auto &entry : range) {
		const uint32_t started = SDL_GetTicks();
		CtrConnector connector(sock, entry.endpoint(), started);
		bool finished = false;
		while (!finished && SDL_GetTicks() - started < 20000) {
			finished = connector.Poll(SDL_GetTicks(), errorCode);
			CtrPumpNetworkProgress();
			if (!finished)
				SDL_Delay(5);
		}
		if (!finished)
			errorCode = asio::error::timed_out;
		if (!errorCode)
			break;
	}
	if (errorCode) {
		asio::error_code ignored;
		sock.close(ignored);
	}
#else
	asio::connect(sock, range, errorCode);
#endif
	if (errorCode) {
		SDL_SetError("%s", errorCode.message().c_str());
		return -1;
	}

	return JoinConnected();
}

int tcp_client::JoinConnected()
{
	passwordRequired = false;
	connectionLost = disconnected = false;
	sendQueue.clear();
	constexpr int MsSleep = 10;
#ifdef __3DS__
	constexpr int NoSleep = 1500;
#else
	constexpr int NoSleep = 250;
#endif

	asio::error_code errorCode;
	const asio::ip::tcp::no_delay option(true);
	sock.set_option(option, errorCode);
	if (errorCode)
		LogError("Client error setting socket option: {}", errorCode.message());

	StartReceive();
	{
		cookie_self = packet_out::GenerateCookie();
		std::expected<std::unique_ptr<packet>, PacketError> pkt
		    = pktfty->make_packet<PT_JOIN_REQUEST>(
		        PLR_BROADCAST, PLR_MASTER, cookie_self, game_init_info);
		if (!pkt.has_value()) {
			const std::string_view message = pkt.error().what();
			SDL_SetError("make_packet: %s", std::string(message).c_str());
			return -1;
		}
		std::expected<void, PacketError> sendResult = send(**pkt);
		if (!sendResult.has_value()) {
			const std::string_view message = sendResult.error().what();
			SDL_SetError("send: %s", std::string(message).c_str());
			return -1;
		}
		for (auto i = 0; i < NoSleep; ++i) {
			std::expected<void, PacketError> pollResult = poll();
			if (!pollResult.has_value()) {
				const std::string_view message = pollResult.error().what();
				SDL_SetError("%s", std::string(message).c_str());
				return -1;
			}
			if (plr_self != PLR_BROADCAST)
				break; // join successful
#ifdef __3DS__
			CtrPumpNetworkProgress();
#endif
			SDL_Delay(MsSleep);
		}
	}
	if (plr_self == PLR_BROADCAST) {
		const std::string_view message = _("Unable to connect");
		SDL_SetError("%s", std::string(message).c_str());
		return -1;
	}

	return plr_self;
}

bool tcp_client::IsGameHost()
{
	return local_server != nullptr;
}

std::expected<void, PacketError> tcp_client::poll()
{
	// A completed async_connect can exhaust the context before receive/write
	// handlers are queued. Restart it before driving the new handshake work.
	ioc.restart();
	for (unsigned budget = 0; budget < 64 && ioc.poll_one() > 0; ++budget) {
		if (local_server != nullptr) {
			std::expected<void, PacketError> serverResult = local_server->CheckIoHandlerError();
			if (!serverResult.has_value())
				return serverResult;
		}
		if (ioHandlerResult == std::nullopt)
			continue;
		std::expected<void, PacketError> packetError = std::unexpected(*ioHandlerResult);
		ioHandlerResult = std::nullopt;
		return packetError;
	}
	return {};
}

void tcp_client::HandleReceive(const asio::error_code &error, size_t bytesRead)
{
	if (error) {
		disconnected = true;
		connectionLost = plr_self != PLR_BROADCAST && error != asio::error::operation_aborted;
		const PacketError packetError = IoHandlerError(error.message());
		RaiseIoHandlerError(packetError);
		return;
	}
	if (bytesRead == 0) {
		const PacketError packetError(_("error: read 0 bytes from server"));
		RaiseIoHandlerError(packetError);
		return;
	}
	recv_buffer.resize(bytesRead);
	if (tls != nullptr) {
		buffer_t plain;
		if (!tls->Receive(recv_buffer, plain)) {
			disconnected = true;
			connectionLost = plr_self != PLR_BROADCAST;
			RaiseIoHandlerError(PacketError(StrCat("TLS error ", tls->LastError())));
			return;
		}
		recv_buffer = std::move(plain);
	}
	if (!recv_buffer.empty())
		recv_queue.Write(std::move(recv_buffer));
	recv_buffer.resize(frame_queue::max_frame_size);
	while (true) {
		std::expected<bool, PacketError> ready = recv_queue.PacketReady();
		if (!ready.has_value()) {
			RaiseIoHandlerError(ready.error());
			return;
		}
		if (!*ready)
			break;
		if (recv_queue.ReadPacketFlags() == TcpErrorCodeFlags) {
			HandleTcpErrorCode();
			return;
		}
		std::expected<buffer_t, PacketError> received = recv_queue.ReadPacket();
		if (received.has_value() && !received->empty() && received->front() == PT_WORLD) {
			HandleServerPacket(*received);
			continue;
		}
		std::expected<void, PacketError> result
		    = std::move(received)
		          .and_then([this](buffer_t &&pktData) { return pktfty->make_packet(pktData); })
		          .and_then([this](std::unique_ptr<packet> &&pkt) { return RecvLocal(*pkt); });
		if (!result.has_value()) {
			RaiseIoHandlerError(result.error());
			return;
		}
	}
	StartReceive();
}

void tcp_client::StartReceive()
{
	if (tls != nullptr && tls->IsClosed()) {
		HandleReceive(asio::error::eof, 0);
		return;
	}
	sock.async_receive(
	    asio::buffer(recv_buffer),
	    std::bind(&tcp_client::HandleReceive, this, std::placeholders::_1, std::placeholders::_2));
}

void tcp_client::HandleSend(const asio::error_code &error, size_t /*bytesSent*/)
{
	if (error)
		RaiseIoHandlerError(error.message());
}

void tcp_client::HandleTcpErrorCode()
{
	std::expected<buffer_t, PacketError> packet = recv_queue.ReadPacket();
	if (!packet.has_value()) {
		RaiseIoHandlerError(packet.error());
		return;
	}

	buffer_t pktData = *packet;
	if (pktData.size() != 1) {
		RaiseIoHandlerError(PacketError());
		return;
	}

	auto code = static_cast<PacketError::ErrorCode>(pktData[0]);
	if (code == PacketError::ErrorCode::DecryptionFailed)
		RaiseIoHandlerError(PacketError(code, _("Server failed to decrypt your packet. Check if you typed the password correctly.")));
	else
		RaiseIoHandlerError(std::format("Unknown error code received from server: {:#04x}", pktData[0]));
}

std::expected<void, PacketError> tcp_client::send(packet &pkt)
{
	return SendRaw(pkt.Data());
}

std::expected<void, PacketError> tcp_client::SendRaw(const buffer_t &data)
{
	std::expected<buffer_t, PacketError> frame = frame_queue::MakeFrame(data);
	if (!frame.has_value())
		return std::unexpected(frame.error());
	if (tls != nullptr)
		*frame = tls->Encrypt(*frame);
	sendQueue.push_back(std::move(*frame));
	if (sendQueue.size() == 1)
		WriteNext();
	return {};
}

void tcp_client::WriteNext()
{
	asio::async_write(sock, asio::buffer(sendQueue.front()), [this](const asio::error_code &error, size_t bytesSent) {
		HandleSend(error, bytesSent);
		if (error) {
			sendQueue.clear();
			return;
		}
		sendQueue.pop_front();
		if (!sendQueue.empty())
			WriteNext();
	});
}

void tcp_client::FlushSends(uint32_t milliseconds)
{
	const uint32_t started = SDL_GetTicks();
	while (!sendQueue.empty() && !disconnected && SDL_GetTicks() - started < milliseconds) {
		process_network_packets();
		SDL_Delay(5);
	}
}

void tcp_client::DisconnectNet(plr_t plr)
{
	if (local_server != nullptr)
		local_server->DisconnectNet(plr);
}

bool tcp_client::SNetLeaveGame(net::leaveinfo_t type)
{
	auto ret = base::SNetLeaveGame(type);
	process_network_packets();
	FlushSends(500);
	if (local_server != nullptr)
		local_server->Close();
	sock.close();
	return ret;
}

std::string tcp_client::make_default_gamename()
{
	return std::string(GetOptions().Network.szBindAddress);
}

void tcp_client::RaiseIoHandlerError(const PacketError &error)
{
	if (error.code() == PacketError::ErrorCode::DecryptionFailed)
		passwordRequired = true;
	ioHandlerResult.emplace(error);
}

tcp_client::~tcp_client()
    = default;

} // namespace devilution::net
