/**
 * @file Ntp.cpp
 * @brief SNTP packet handling, clock ratio and the network query.
 */
// getifaddrs() is a BSD extension; with -std=c++17 Haiku's <ifaddrs.h> declares it
// only under _DEFAULT_SOURCE.
#ifndef _DEFAULT_SOURCE
#	define _DEFAULT_SOURCE
#endif

#include "Ntp.h"

#include "Platform.h"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace rb {

namespace {

uint64_t
ReadTimestamp(const uint8_t* bytes)
{
	uint64_t value = 0;
	for (int i = 0; i < 8; i++)
		value = (value << 8) | bytes[i];
	return value;
}


void
WriteTimestamp(uint8_t* bytes, uint64_t value)
{
	for (int i = 7; i >= 0; i--) {
		bytes[i] = static_cast<uint8_t>(value & 0xff);
		value >>= 8;
	}
}

}	// namespace


int64_t
NtpTimestampToUs(uint64_t timestamp)
{
	int64_t seconds = static_cast<int64_t>(timestamp >> 32);
	uint64_t fraction = timestamp & 0xffffffffULL;
	return seconds * 1000000 + static_cast<int64_t>((fraction * 1000000ULL) >> 32);
}


uint64_t
UsToNtpTimestamp(int64_t us)
{
	uint64_t seconds = static_cast<uint64_t>(us / 1000000);
	uint64_t micros = static_cast<uint64_t>(us % 1000000);
	return (seconds << 32) | ((micros << 32) / 1000000ULL);
}


void
BuildNtpRequest(uint8_t packet[kNtpPacketSize], uint64_t nonce)
{
	memset(packet, 0, kNtpPacketSize);
	packet[0] = (0 << 6) | (4 << 3) | 3;	// LI 0, VN 4, mode 3 (client)
	WriteTimestamp(packet + 40, nonce);	// transmit timestamp
}


bool
ParseNtpResponse(const uint8_t* packet, size_t size, uint64_t nonce, NtpServerTimes* times,
	std::string* error)
{
	if (size < kNtpPacketSize) {
		*error = "short reply";
		return false;
	}
	int leap = packet[0] >> 6;
	int mode = packet[0] & 7;
	int stratum = packet[1];
	if (mode != 4) {
		*error = "reply is not mode 4 (server)";
		return false;
	}
	if (stratum == 0 || stratum > 15) {
		*error = "server stratum " + std::to_string(stratum) + " (kiss-o'-death or invalid)";
		return false;
	}
	if (leap == 3) {
		*error = "server clock unsynchronized (leap indicator 3)";
		return false;
	}
	if (ReadTimestamp(packet + 24) != nonce) {
		*error = "originate timestamp does not match the request";
		return false;
	}
	times->receiveUs = NtpTimestampToUs(ReadTimestamp(packet + 32));
	times->transmitUs = NtpTimestampToUs(ReadTimestamp(packet + 40));
	times->stratum = stratum;
	if (times->transmitUs < times->receiveUs) {
		*error = "server transmit time before receive time";
		return false;
	}
	return true;
}


NtpPoint
MakeNtpPoint(int64_t sendUs, int64_t receiveUs, const NtpServerTimes& server)
{
	NtpPoint point;
	point.localUs = sendUs + (receiveUs - sendUs) / 2;
	point.serverUs = server.receiveUs + (server.transmitUs - server.receiveUs) / 2;
	point.delayUs = (receiveUs - sendUs) - (server.transmitUs - server.receiveUs);
	return point;
}


double
ClockRatio(const NtpPoint& start, const NtpPoint& end)
{
	int64_t local = end.localUs - start.localUs;
	if (local <= 0)
		return 0;
	return static_cast<double>(end.serverUs - start.serverUs) / static_cast<double>(local);
}


bool
NetworkUp(std::string* reason)
{
	struct ifaddrs* list = nullptr;
	if (getifaddrs(&list) != 0) {
		*reason = "getifaddrs failed";
		return false;
	}
	bool up = false;
	for (struct ifaddrs* entry = list; entry != nullptr && !up; entry = entry->ifa_next) {
		if (entry->ifa_addr == nullptr || (entry->ifa_flags & IFF_LOOPBACK) != 0)
			continue;
		int family = entry->ifa_addr->sa_family;
		if (family == AF_INET) {
			const struct sockaddr_in* in = reinterpret_cast<const struct sockaddr_in*>(
				entry->ifa_addr);
			up = in->sin_addr.s_addr != 0;
		} else if (family == AF_INET6)
			up = true;
	}
	freeifaddrs(list);
	if (!up)
		*reason = "no non-loopback interface with an address";
	return up;
}


bool
ResolveNtpServer(const std::string& server, std::string* address, std::string* reason)
{
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	struct addrinfo* result = nullptr;
	int status = getaddrinfo(server.c_str(), "123", &hints, &result);
	if (status != 0 || result == nullptr) {
		*reason = "cannot resolve " + server + ": " + gai_strerror(status);
		return false;
	}
	char text[INET_ADDRSTRLEN];
	const struct sockaddr_in* in = reinterpret_cast<const struct sockaddr_in*>(result->ai_addr);
	inet_ntop(AF_INET, &in->sin_addr, text, sizeof(text));
	*address = text;
	freeaddrinfo(result);
	return true;
}


bool
ResolveWithTimeout(const std::function<bool(std::string*, std::string*)>& resolve,
	int64_t timeoutUs, std::string* address, std::string* reason)
{
	// Shared with the helper, which may outlive this call after a timeout.
	struct State {
		std::mutex lock;
		std::condition_variable finished;
		bool done = false;
		bool ok = false;
		std::string address;
		std::string reason;
	};
	std::shared_ptr<State> state = std::make_shared<State>();
	std::thread helper([state, resolve]() {
		std::string resolved, why;
		bool ok = resolve(&resolved, &why);
		std::lock_guard<std::mutex> guard(state->lock);
		state->ok = ok;
		state->address = resolved;
		state->reason = why;
		state->done = true;
		state->finished.notify_all();
	});
	helper.detach();

	std::unique_lock<std::mutex> guard(state->lock);
	if (!state->finished.wait_for(guard, std::chrono::microseconds(timeoutUs),
			[&state]() { return state->done; })) {
		char seconds[32];
		snprintf(seconds, sizeof(seconds), "%g", timeoutUs / 1e6);
		*reason = std::string("dns-timeout: the server name did not resolve within ")
			+ seconds + " s";
		return false;
	}
	*address = state->address;
	*reason = state->reason;
	return state->ok;
}


bool
QueryNtp(const std::string& address, Platform& platform, NtpPoint* point, std::string* reason)
{
	struct sockaddr_in server;
	memset(&server, 0, sizeof(server));
	server.sin_family = AF_INET;
	server.sin_port = htons(123);
	if (inet_pton(AF_INET, address.c_str(), &server.sin_addr) != 1) {
		*reason = "bad server address " + address;
		return false;
	}
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) {
		*reason = std::string("socket: ") + strerror(errno);
		return false;
	}
	// The nonce only has to be unpredictable enough to match the reply.
	uint64_t nonce = (static_cast<uint64_t>(platform.Now()) << 20)
		^ static_cast<uint64_t>(getpid());
	uint8_t packet[kNtpPacketSize];
	BuildNtpRequest(packet, nonce);

	int64_t send = platform.Now();
	bool ok = sendto(fd, packet, sizeof(packet), 0,
		reinterpret_cast<struct sockaddr*>(&server), sizeof(server))
		== static_cast<ssize_t>(sizeof(packet));
	if (!ok)
		*reason = std::string("sendto: ") + strerror(errno);
	int64_t deadline = send + kNtpTimeoutUs;
	while (ok) {
		int64_t left = deadline - platform.Now();
		if (left <= 0) {
			*reason = "no answer within 2 s";
			ok = false;
			break;
		}
		struct pollfd waitFor = {fd, POLLIN, 0};
		int ready = poll(&waitFor, 1, static_cast<int>((left + 999) / 1000));
		if (ready < 0 && errno == EINTR)
			continue;
		if (ready <= 0) {
			*reason = "no answer within 2 s";
			ok = false;
			break;
		}
		uint8_t reply[128];
		ssize_t size = recv(fd, reply, sizeof(reply), 0);
		int64_t receive = platform.Now();
		NtpServerTimes times;
		std::string error;
		if (size > 0 && ParseNtpResponse(reply, static_cast<size_t>(size), nonce, &times,
				&error)) {
			*point = MakeNtpPoint(send, receive, times);
			break;
		}
		// A stray or bad datagram: keep waiting until the deadline.
		if (size > 0)
			*reason = error;
	}
	close(fd);
	return ok;
}

}	// namespace rb
