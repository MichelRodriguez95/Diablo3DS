#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dvlnet/tcp_client.h"

namespace devilution::net {

/** The online server in use, chosen by the player in the Online menu. */
struct HellsgateServer {
	/** "IP" or "IP:port". */
	std::string address;
	/** Normalized: 16 characters. */
	std::string token;
};

HellsgateServer &CurrentHellsgateServer();

/** "1.2.3.4" or "1.2.3.4:5678". */
bool IsHellsgateAddress(std::string_view address);

/** @brief Removes separators and fixes look-alike letters. Empty if it is not a token. */
std::string NormalizeHellsgateToken(std::string_view text);
std::string FormatHellsgateToken(std::string_view token);

struct HellsgateWelcome {
	std::string serverName;
	std::string userName;
	/** Translated; empty if the server accepted the token. */
	std::string error;
};

/** Checks that the server answers and accepts the token. */
HellsgateWelcome CheckHellsgateServer();

/** Only list the rooms with this ID or name. */
void SetHellsgateFilter(std::string_view filter);
std::string_view HellsgateFilter();

/** Why the last list of rooms failed. Empty if it did not fail. */
const std::string &HellsgateListError();
bool HellsgateListReceived();

class HellsgateRequest;

/**
 * Plays through a room of a Hellsgate server.
 *
 * After a short text exchange that identifies the player and picks the room, the connection carries the same
 * packets as a Client-Server game. The server takes the place of the tcp_server of the host.
 */
class hellsgate_client : public tcp_client {
public:
	hellsgate_client();
	~hellsgate_client() override;

	int create(std::string_view name) override;
	int join(std::string_view roomId) override;

	void setup_password(std::string password) override;
	void clear_password() override;

	void process_network_packets() override;
	bool send_info_request() override;
	void clear_gamelist() override;
	std::vector<GameInfo> get_gamelist() override;
	std::string make_default_gamename() override;

protected:
	bool IsGameHost() override { return isCreator_; }

private:
	int EnterRoom(std::string command);
	void UpdateRoomList();

	bool isCreator_ = false;
	std::string roomPassword_;
	asio::io_context lobbyIoc_;
	std::shared_ptr<HellsgateRequest> listRequest_;
	std::vector<GameInfo> rooms_;
};

} // namespace devilution::net
