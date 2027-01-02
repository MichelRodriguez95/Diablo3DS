#pragma once

#include <deque>
#include <memory>
#include <utility>
#include <string>

#include <asio/ts/buffer.hpp>
#include <asio/ts/internet.hpp>
#include <asio/ts/io_context.hpp>
#include <asio/ts/net.hpp>
#include <asio_handle_exception.hpp>

#include "dvlnet/base.h"
#include "dvlnet/frame_queue.h"
#include "dvlnet/packet.h"
#include "dvlnet/tcp_server.h"
#include "dvlnet/tls_session.h"

namespace devilution::net {

class tcp_client : public base {
public:
	int create(std::string_view addrstr) override;
	int join(std::string_view addrstr) override;
	bool join_requires_password() const override { return passwordRequired; }

	std::expected<void, PacketError> poll() override;
	std::expected<void, PacketError> send(packet &pkt) override;
	void DisconnectNet(plr_t plr) override;

	bool SNetLeaveGame(net::leaveinfo_t type) override;

	~tcp_client() override;

	std::string make_default_gamename() override;

protected:
	bool IsGameHost() override;
	bool take_connection_lost() override { return std::exchange(connectionLost, false); }

	/** @brief Asks for a place in the game on the other side of a connected socket. */
	int JoinConnected();

	/** @brief Sends a packet that is not for the other players. */
	std::expected<void, PacketError> SendRaw(const buffer_t &data);
	/** @brief Receives the answers of the server to those packets. */
	virtual void HandleServerPacket(const buffer_t &data) { }
	/** @brief Keeps sending until nothing is left, the connection is cut or the time runs out. */
	void FlushSends(uint32_t milliseconds);
	bool IsDisconnected() const { return disconnected; }

	asio::io_context ioc;
	asio::ip::tcp::socket sock = asio::ip::tcp::socket(ioc);
	/** Null if the connection is not encrypted. */
	std::unique_ptr<TlsSession> tls;

private:
	bool passwordRequired = false;
	frame_queue recv_queue;
	buffer_t recv_buffer = buffer_t(frame_queue::max_frame_size);

	asio::ip::tcp::resolver resolver = asio::ip::tcp::resolver(ioc);
	std::unique_ptr<tcp_server> local_server; // must be declared *after* ioc

	std::optional<PacketError> ioHandlerResult;
	bool connectionLost = false;
	bool disconnected = false;
	/** Frames go out one at a time: simultaneous writes could get mixed when the socket only takes a part. */
	std::deque<buffer_t> sendQueue;

	void HandleReceive(const asio::error_code &error, size_t bytesRead);
	void StartReceive();
	void WriteNext();
	void HandleSend(const asio::error_code &error, size_t bytesSent);
	void HandleTcpErrorCode();

	void RaiseIoHandlerError(const PacketError &error);
};

} // namespace devilution::net
