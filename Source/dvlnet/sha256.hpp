#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace devilution::net {

using Sha256Digest = std::array<uint8_t, 32>;

/** SHA-256 (FIPS 180-4). Only for short messages, such as signing a request to an online server. */
inline Sha256Digest Sha256(std::string_view message)
{
	constexpr uint32_t K[64] = {
		0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
		0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
		0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
		0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
		0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
		0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
		0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
		0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
	};
	uint32_t state[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };

	std::string data { message };
	data += '\x80';
	while (data.size() % 64 != 56)
		data += '\0';
	const uint64_t bits = static_cast<uint64_t>(message.size()) * 8;
	for (int shift = 56; shift >= 0; shift -= 8)
		data += static_cast<char>(bits >> shift);

	for (size_t block = 0; block < data.size(); block += 64) {
		uint32_t w[64];
		for (int i = 0; i < 16; i++) {
			w[i] = 0;
			for (int j = 0; j < 4; j++)
				w[i] = (w[i] << 8) | static_cast<uint8_t>(data[block + i * 4 + j]);
		}
		for (int i = 16; i < 64; i++) {
			const uint32_t s0 = std::rotr(w[i - 15], 7) ^ std::rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
			const uint32_t s1 = std::rotr(w[i - 2], 17) ^ std::rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
			w[i] = w[i - 16] + s0 + w[i - 7] + s1;
		}
		uint32_t v[8];
		std::memcpy(v, state, sizeof(v));
		for (int i = 0; i < 64; i++) {
			const uint32_t s1 = std::rotr(v[4], 6) ^ std::rotr(v[4], 11) ^ std::rotr(v[4], 25);
			const uint32_t t1 = v[7] + s1 + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
			const uint32_t s0 = std::rotr(v[0], 2) ^ std::rotr(v[0], 13) ^ std::rotr(v[0], 22);
			const uint32_t t2 = s0 + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
			std::memmove(v + 1, v, 7 * sizeof(v[0]));
			v[4] += t1;
			v[0] = t1 + t2;
		}
		for (int i = 0; i < 8; i++)
			state[i] += v[i];
	}

	Sha256Digest digest;
	for (int i = 0; i < 32; i++)
		digest[i] = static_cast<uint8_t>(state[i / 4] >> (24 - 8 * (i % 4)));
	return digest;
}

/** HMAC-SHA-256 (RFC 2104) in lowercase hexadecimal. */
inline std::string HmacSha256Hex(std::string_view key, std::string_view message)
{
	const auto asText = [](const Sha256Digest &digest) { return std::string(digest.begin(), digest.end()); };
	std::string block = key.size() > 64 ? asText(Sha256(key)) : std::string(key);
	block.resize(64, '\0');
	std::string inner = block;
	std::string outer = block;
	for (char &c : inner) c ^= 0x36;
	for (char &c : outer) c ^= 0x5c;
	std::string hex;
	for (const uint8_t byte : Sha256(outer + asText(Sha256(inner.append(message))))) {
		hex += "0123456789abcdef"[byte >> 4];
		hex += "0123456789abcdef"[byte & 15];
	}
	return hex;
}

} // namespace devilution::net
