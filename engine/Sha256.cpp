/**
 * @file Sha256.cpp
 * @brief SHA-256 implementation (FIPS 180-4).
 */
#include "Sha256.h"

#include <cstdio>
#include <cstring>

namespace rb {

namespace {

const uint32_t kRoundConstants[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
	0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
	0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
	0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
	0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
	0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
	0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
	0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
	0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};


inline uint32_t
RotateRight(uint32_t value, int bits)
{
	return (value >> bits) | (value << (32 - bits));
}

}	// namespace


Sha256::Sha256()
	:
	fState{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f,
		0x9b05688c, 0x1f83d9ab, 0x5be0cd19},
	fBitCount(0),
	fBufferLength(0)
{
}


void
Sha256::Update(const void* data, size_t length)
{
	const uint8_t* bytes = static_cast<const uint8_t*>(data);
	fBitCount += static_cast<uint64_t>(length) * 8;
	while (length > 0) {
		size_t chunk = 64 - fBufferLength;
		if (chunk > length)
			chunk = length;
		memcpy(fBuffer + fBufferLength, bytes, chunk);
		fBufferLength += chunk;
		bytes += chunk;
		length -= chunk;
		if (fBufferLength == 64) {
			_Transform(fBuffer);
			fBufferLength = 0;
		}
	}
}


std::string
Sha256::FinishHex()
{
	// Padding: 0x80, zeros up to 56 mod 64, then the bit count big-endian.
	// fBitCount is captured first because Update() would advance it.
	uint64_t bitCount = fBitCount;
	uint8_t pad = 0x80;
	Update(&pad, 1);
	uint8_t zero = 0;
	while (fBufferLength != 56)
		Update(&zero, 1);
	uint8_t lengthBytes[8];
	for (int i = 0; i < 8; i++)
		lengthBytes[i] = static_cast<uint8_t>(bitCount >> (56 - 8 * i));
	Update(lengthBytes, 8);

	static const char kHex[] = "0123456789abcdef";
	std::string hex;
	hex.reserve(64);
	for (uint32_t word : fState) {
		for (int shift = 28; shift >= 0; shift -= 4)
			hex += kHex[(word >> shift) & 0xf];
	}
	return hex;
}


void
Sha256::_Transform(const uint8_t block[64])
{
	uint32_t w[64];
	for (int i = 0; i < 16; i++) {
		w[i] = (uint32_t(block[4 * i]) << 24) | (uint32_t(block[4 * i + 1]) << 16)
			| (uint32_t(block[4 * i + 2]) << 8) | uint32_t(block[4 * i + 3]);
	}
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = RotateRight(w[i - 15], 7) ^ RotateRight(w[i - 15], 18)
			^ (w[i - 15] >> 3);
		uint32_t s1 = RotateRight(w[i - 2], 17) ^ RotateRight(w[i - 2], 19)
			^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}

	uint32_t a = fState[0], b = fState[1], c = fState[2], d = fState[3];
	uint32_t e = fState[4], f = fState[5], g = fState[6], h = fState[7];
	for (int i = 0; i < 64; i++) {
		uint32_t s1 = RotateRight(e, 6) ^ RotateRight(e, 11) ^ RotateRight(e, 25);
		uint32_t choose = (e & f) ^ (~e & g);
		uint32_t t1 = h + s1 + choose + kRoundConstants[i] + w[i];
		uint32_t s0 = RotateRight(a, 2) ^ RotateRight(a, 13) ^ RotateRight(a, 22);
		uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
		uint32_t t2 = s0 + majority;
		h = g;
		g = f;
		f = e;
		e = d + t1;
		d = c;
		c = b;
		b = a;
		a = t1 + t2;
	}
	fState[0] += a;
	fState[1] += b;
	fState[2] += c;
	fState[3] += d;
	fState[4] += e;
	fState[5] += f;
	fState[6] += g;
	fState[7] += h;
}


std::string
Sha256Hex(const std::string& data)
{
	Sha256 hash;
	hash.Update(data.data(), data.size());
	return hash.FinishHex();
}


bool
Sha256File(const std::string& path, std::string* hex)
{
	FILE* file = fopen(path.c_str(), "rb");
	if (file == nullptr)
		return false;

	Sha256 hash;
	char buffer[65536];
	size_t count;
	while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0)
		hash.Update(buffer, count);
	bool ok = ferror(file) == 0;
	fclose(file);
	if (ok)
		*hex = hash.FinishHex();
	return ok;
}

}	// namespace rb
