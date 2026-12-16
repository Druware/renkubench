/**
 * @file Sha256.h
 * @brief SHA-256 (FIPS 180-4) for identity files and kit hashes.
 *
 * Self-contained so the engine needs no crypto library (SPEC §10). Portable
 * C++17; also built on the host for the host-side tests.
 */
#ifndef RENKUBENCH_SHA256_H
#define RENKUBENCH_SHA256_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace rb {

/**
 * @brief Incremental SHA-256.
 *
 * Call Update() any number of times, then FinishHex() once. After
 * FinishHex() the object must not be updated again.
 */
class Sha256 {
public:
	Sha256();

	/** @brief Feeds @p length bytes from @p data into the hash. */
	void Update(const void* data, size_t length);

	/** @brief Completes the hash and returns it as 64 lowercase hex digits. */
	std::string FinishHex();

private:
	void _Transform(const uint8_t block[64]);

	uint32_t fState[8];
	uint64_t fBitCount;
	uint8_t fBuffer[64];
	size_t fBufferLength;
};

/** @brief SHA-256 of a byte string, as 64 lowercase hex digits. */
std::string Sha256Hex(const std::string& data);

/**
 * @brief SHA-256 of a file's contents.
 * @param path File to read.
 * @param hex Receives 64 lowercase hex digits on success.
 * @return true on success, false if the file cannot be opened or read.
 */
bool Sha256File(const std::string& path, std::string* hex);

}	// namespace rb

#endif	// RENKUBENCH_SHA256_H
