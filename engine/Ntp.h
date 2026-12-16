/**
 * @file Ntp.h
 * @brief Clock check without a host (SPEC §6.2): SNTP at run start and end.
 *
 * Each query pairs a server time with system_time(): the local midpoint of
 * the round trip (t1 + t4) / 2 with the server midpoint (T2 + T3) / 2. Two
 * such points, one at run start and one at run end, give the ratio
 * NTP elapsed / system_time() elapsed. If it differs from 1 by more than
 * kClockSkewLimit, every row of the run is CLOCK_SKEW. The real-time clock
 * is never used (it is derived from system_time(), SPEC §6.1).
 */
#ifndef RENKUBENCH_NTP_H
#define RENKUBENCH_NTP_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace rb {

class Platform;

/** @brief |ratio - 1| above this is CLOCK_SKEW (SPEC §6.2, an estimate there: 0.5 %). */
const double kClockSkewLimit = 0.005;

/** @brief A query answers within this or the check is skipped (SPEC §6.2). */
const int64_t kNtpTimeoutUs = 2000000;

/** @brief The server name resolves within this or the check is skipped (dns-timeout). */
const int64_t kDnsTimeoutUs = 2000000;

/** @brief Size of an SNTP packet without extensions. */
const size_t kNtpPacketSize = 48;

/** @brief Microseconds since 1900-01-01 (the NTP era 0 epoch) of a 32.32 NTP timestamp. */
int64_t NtpTimestampToUs(uint64_t timestamp);

/** @brief 32.32 NTP timestamp of @p us microseconds since 1900-01-01. */
uint64_t UsToNtpTimestamp(int64_t us);

/**
 * @brief Writes a client request (LI 0, version 4, mode 3) into @p packet.
 * @param nonce Put into the transmit timestamp; the server echoes it as the
 *        originate timestamp, which ties the answer to this request.
 */
void BuildNtpRequest(uint8_t packet[kNtpPacketSize], uint64_t nonce);

/** @brief Server receive (T2) and transmit (T3) times in microseconds since 1900. */
struct NtpServerTimes {
	int64_t receiveUs = 0;
	int64_t transmitUs = 0;
	int stratum = 0;
};

/**
 * @brief Checks and decodes a server reply.
 * @return false with @p error set if it is short, not mode 4 (server), has
 *         stratum 0 (kiss-o'-death) or > 15, leap indicator 3 (unsynchronized),
 *         an originate timestamp other than @p nonce, or T3 < T2.
 */
bool ParseNtpResponse(const uint8_t* packet, size_t size, uint64_t nonce,
	NtpServerTimes* times, std::string* error);

/** @brief One clock comparison point. */
struct NtpPoint {
	int64_t localUs = 0;	///< system_time() midpoint of the round trip
	int64_t serverUs = 0;	///< server midpoint, us since 1900
	int64_t delayUs = 0;	///< round-trip delay minus server processing time
};

/** @brief The point of one exchange: local t1 (send) and t4 (receive), server times. */
NtpPoint MakeNtpPoint(int64_t sendUs, int64_t receiveUs, const NtpServerTimes& server);

/** @brief NTP elapsed / system_time() elapsed between two points; 0 if not computable. */
double ClockRatio(const NtpPoint& start, const NtpPoint& end);

/** @brief True if a non-loopback interface has an IPv4 or IPv6 address (getifaddrs). */
bool NetworkUp(std::string* reason);

/**
 * @brief Resolves @p server (UDP port 123) to a numeric address.
 * @return false with @p reason set if it cannot be resolved.
 */
bool ResolveNtpServer(const std::string& server, std::string* address, std::string* reason);

/**
 * @brief Runs @p resolve in a helper thread and waits at most @p timeoutUs.
 *
 * getaddrinfo() has no timeout of its own; a run must not hang at its start
 * on a bad network (SPEC §6.2). On timeout this returns false with @p reason
 * starting with "dns-timeout"; the helper thread is detached and finishes on
 * its own (its result is dropped).
 */
bool ResolveWithTimeout(const std::function<bool(std::string*, std::string*)>& resolve,
	int64_t timeoutUs, std::string* address, std::string* reason);

/**
 * @brief One SNTP exchange with the numeric @p address, timed with Platform::Now().
 * @return false with @p reason set on no answer within kNtpTimeoutUs or a bad answer.
 */
bool QueryNtp(const std::string& address, Platform& platform, NtpPoint* point,
	std::string* reason);

}	// namespace rb

#endif	// RENKUBENCH_NTP_H
