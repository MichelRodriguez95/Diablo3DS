#include "dvlnet/tls_session.h"

#ifdef PACKET_ENCRYPTION
#include <algorithm>
#include <cstring>
#include <utility>

#include <mbedtls/ssl.h>
#include <sodium.h>

namespace devilution::net {

struct TlsSession::Context {
	Context()
	{
		mbedtls_ssl_init(&ssl);
		mbedtls_ssl_config_init(&config);
	}
	~Context()
	{
		mbedtls_ssl_free(&ssl);
		mbedtls_ssl_config_free(&config);
	}
	mbedtls_ssl_context ssl;
	mbedtls_ssl_config config;
};

TlsSession::TlsSession()
    : context_(std::make_unique<Context>())
{
}

TlsSession::~TlsSession() = default;

std::unique_ptr<TlsSession> TlsSession::Create()
{
	if (sodium_init() < 0)
		return nullptr;
	std::unique_ptr<TlsSession> session { new TlsSession() };
	auto &[ssl, config] = *session->context_;
	if (mbedtls_ssl_config_defaults(&config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0)
		return nullptr;
	// Any certificate will do: home servers sign their own.
	mbedtls_ssl_conf_authmode(&config, MBEDTLS_SSL_VERIFY_NONE);
	mbedtls_ssl_conf_rng(
	    &config, [](void *, unsigned char *out, size_t size) { randombytes_buf(out, size); return 0; }, nullptr);
	if (mbedtls_ssl_setup(&ssl, &config) != 0)
		return nullptr;
	mbedtls_ssl_set_bio(
	    &ssl, session.get(),
	    [](void *self, const unsigned char *data, size_t size) {
		    auto &outgoing = static_cast<TlsSession *>(self)->outgoing_;
		    outgoing.insert(outgoing.end(), data, data + size);
		    return static_cast<int>(size);
	    },
	    [](void *self, unsigned char *data, size_t size) -> int {
		    auto &session = *static_cast<TlsSession *>(self);
		    const size_t available = std::min(size, session.incoming_.size() - session.incomingRead_);
		    if (available == 0)
			    return MBEDTLS_ERR_SSL_WANT_READ;
		    std::memcpy(data, session.incoming_.data() + session.incomingRead_, available);
		    session.incomingRead_ += available;
		    return static_cast<int>(available);
	    },
	    nullptr);
	return session;
}

bool TlsSession::Receive(std::span<const unsigned char> encrypted, std::vector<unsigned char> &plain)
{
	if (lastError_ != 0)
		return false;
	incoming_.erase(incoming_.begin(), incoming_.begin() + static_cast<std::ptrdiff_t>(incomingRead_));
	incomingRead_ = 0;
	incoming_.insert(incoming_.end(), encrypted.begin(), encrypted.end());

	int result = 0;
	if (!ready_) {
		result = mbedtls_ssl_handshake(&context_->ssl);
		ready_ = result == 0;
	}
	while (ready_) {
		unsigned char chunk[2048];
		result = mbedtls_ssl_read(&context_->ssl, chunk, sizeof(chunk));
		if (result <= 0)
			break;
		plain.insert(plain.end(), chunk, chunk + result);
	}
	closed_ = result == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
	if (closed_ || result == 0 || result == MBEDTLS_ERR_SSL_WANT_READ)
		return true;
	lastError_ = result;
	return false;
}

std::vector<unsigned char> TlsSession::Encrypt(std::span<const unsigned char> plain)
{
	while (ready_ && !plain.empty()) {
		const int written = mbedtls_ssl_write(&context_->ssl, plain.data(), plain.size());
		if (written <= 0) {
			lastError_ = written;
			outgoing_.clear();
			break;
		}
		plain = plain.subspan(static_cast<size_t>(written));
	}
	return TakeOutput();
}

std::vector<unsigned char> TlsSession::TakeOutput()
{
	return std::exchange(outgoing_, {});
}

} // namespace devilution::net

#else

namespace devilution::net {

struct TlsSession::Context { };
TlsSession::TlsSession() = default;
TlsSession::~TlsSession() = default;
std::unique_ptr<TlsSession> TlsSession::Create() { return nullptr; }
bool TlsSession::Receive(std::span<const unsigned char> /*encrypted*/, std::vector<unsigned char> & /*plain*/) { return false; }
std::vector<unsigned char> TlsSession::Encrypt(std::span<const unsigned char> /*plain*/) { return {}; }
std::vector<unsigned char> TlsSession::TakeOutput() { return {}; }

} // namespace devilution::net

#endif
