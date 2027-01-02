#pragma once

#include <cerrno>
#include <cstdint>

#include <sys/socket.h>

#include <asio/ip/tcp.hpp>

namespace devilution {

/**
 * @brief Connects a socket step by step, without stopping the game.
 *
 * On the 3DS a socket can be reported as writable while it is still connecting. Its
 * SO_ERROR is then -26, the system's own number for EINPROGRESS, and asio's
 * async_connect takes that for a failure. Asking connect() again has no such doubt:
 * it answers "in progress" until it answers "already connected".
 */
class CtrConnector {
public:
	CtrConnector(asio::ip::tcp::socket &socket, const asio::ip::tcp::endpoint &endpoint, uint32_t now)
	    : socket_(socket)
	    , attemptStarted_(now)
	    , lastTry_(now - RetryInterval)
	    , endpoint_(endpoint)
	{
		Open();
	}

	/** @return Whether it has finished; `error` is then empty if it is connected. */
	bool Poll(uint32_t now, asio::error_code &error)
	{
		error = openError_;
		if (error)
			return true;
		if (now - lastTry_ < RetryInterval)
			return false;
		lastTry_ = now;

		if (::connect(socket_.native_handle(), reinterpret_cast<const sockaddr *>(endpoint_.data()), static_cast<socklen_t>(endpoint_.size())) == 0 || errno == EISCONN) {
			socket_.non_blocking(false, error);
			return true;
		}
		firstError = errno;
		if (firstError == EINPROGRESS || firstError == EALREADY || firstError == EAGAIN || firstError == EWOULDBLOCK || firstError == EINTR) {
			// On a poor Wi-Fi the request or its answer may be lost: ask again from a new socket.
			if (now - attemptStarted_ >= AttemptTime) {
				attemptStarted_ = now;
				Open();
			}
			return false;
		}
		if (firstError == ECONNREFUSED || firstError == ECONNRESET || firstError == EHOSTUNREACH || firstError == ENETUNREACH || firstError == ETIMEDOUT) {
			error = asio::error_code(firstError, asio::error::get_system_category());
			return true;
		}

		// The system does not accept connecting step by step: a plain connect, which stops the game while it waits.
		asio::error_code ignored;
		socket_.close(ignored);
		socket_.open(endpoint_.protocol(), error);
		if (!error)
			socket_.connect(endpoint_, error);
		return true;
	}

	/** Last answer of the step by step connection, for the error details. */
	int firstError = 0;

private:
	static constexpr uint32_t RetryInterval = 50;
	static constexpr uint32_t AttemptTime = 4000;

	void Open()
	{
		asio::error_code ignored;
		socket_.close(ignored);
		socket_.open(endpoint_.protocol(), openError_);
		if (!openError_)
			socket_.non_blocking(true, openError_);
	}

	asio::ip::tcp::socket &socket_;
	asio::error_code openError_;
	uint32_t attemptStarted_;
	uint32_t lastTry_;
	asio::ip::tcp::endpoint endpoint_; // must be last: the 3DS sockaddr ends in a flexible array
};

} // namespace devilution
