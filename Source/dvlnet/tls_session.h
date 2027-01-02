#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace devilution::net {

/**
 * The client side of a TLS 1.2 connection, without the socket: whoever owns it moves the encrypted bytes.
 *
 * It accepts any certificate, so it protects from those who only listen, not from a server that pretends to be another.
 */
class TlsSession {
public:
	/** @return null if it could not be prepared. */
	static std::unique_ptr<TlsSession> Create();
	~TlsSession();

	/**
	 * @brief Processes bytes from the server. Call it once without any to start.
	 * @param plain Receives the decrypted data, added at the end.
	 * @return false if the connection is no longer valid.
	 */
	bool Receive(std::span<const unsigned char> encrypted, std::vector<unsigned char> &plain);

	/** @brief Encrypts data for the server. Empty if it fails. */
	std::vector<unsigned char> Encrypt(std::span<const unsigned char> plain);

	/** @brief Takes what the handshake wants to send. */
	std::vector<unsigned char> TakeOutput();

	bool IsReady() const { return ready_; }
	/** The server said goodbye. It may keep the socket open until we close it. */
	bool IsClosed() const { return closed_; }
	/** mbedTLS code of the last failure. */
	int LastError() const { return lastError_; }

private:
	struct Context;
	TlsSession();

	std::unique_ptr<Context> context_;
	std::vector<unsigned char> incoming_;
	size_t incomingRead_ = 0;
	std::vector<unsigned char> outgoing_;
	bool ready_ = false;
	bool closed_ = false;
	int lastError_ = 0;
};

} // namespace devilution::net
