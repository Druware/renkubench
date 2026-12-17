/**
 * @file Platform.h
 * @brief The system calls the runner and monitor use, behind one interface.
 *
 * The base class is a POSIX implementation (used by the host-side tests);
 * HaikuPlatform (PlatformHaiku.cpp) adds the Haiku kernel calls: system_time(),
 * get_next_team_info(), get_cpu_info(), kill_team(). No call here forks.
 */
#ifndef RENKUBENCH_PLATFORM_H
#define RENKUBENCH_PLATFORM_H

#include <cstdint>
#include <string>
#include <vector>

namespace rb {

struct NtpPoint;

/** @brief One running team (process): id and command line. */
struct TeamEntry {
	int32_t id = 0;
	std::string args;
};

/** @brief System access for the engine. */
class Platform {
public:
	virtual ~Platform() {}

	/** @brief Monotonic time in microseconds (system_time() on Haiku). */
	virtual int64_t Now();
	/** @brief Real-time clock in microseconds since 1970; used for labels only. */
	virtual int64_t RealTimeUs();
	/** @brief Sleeps @p us microseconds. */
	virtual void Sleep(int64_t us);
	/** @brief Running teams; empty where unsupported. */
	virtual std::vector<TeamEntry> Teams();
	/** @brief Per-CPU active time in microseconds; false where unsupported. */
	virtual bool CpuActiveTimes(std::vector<int64_t>* active);
	/** @brief Kills team/process @p id. */
	virtual bool KillTeam(int32_t id);
	/** @brief Committed memory of team @p id in bytes (sum of its areas' ram_size), -1 if unknown. */
	virtual int64_t TeamMemoryBytes(int32_t id);
	/** @brief The system log the crash check reads. */
	virtual std::string SyslogPath();
	/** @brief Identifies the current boot (resume is refused across boots). */
	virtual std::string BootId();
	/** @brief Network check of SPEC §6.2 (default: rb::NetworkUp()). */
	virtual bool NetworkUp(std::string* reason);
	/** @brief Default: rb::ResolveNtpServer() bounded by kDnsTimeoutUs (reason dns-timeout). */
	virtual bool ResolveNtpServer(const std::string& server, std::string* address,
		std::string* reason);
	/** @brief Default: rb::QueryNtp() with this platform's clock. */
	virtual bool QueryNtp(const std::string& address, NtpPoint* point, std::string* reason);
};

#ifdef __HAIKU__
/** @brief Haiku implementation. */
class HaikuPlatform : public Platform {
public:
	int64_t Now() override;
	int64_t RealTimeUs() override;
	std::vector<TeamEntry> Teams() override;
	bool CpuActiveTimes(std::vector<int64_t>* active) override;
	bool KillTeam(int32_t id) override;
	int64_t TeamMemoryBytes(int32_t id) override;
	std::string BootId() override;
};

/** @brief Directory of the running application binary, or "". */
std::string ApplicationDirectory();

/** @brief find_directory(B_USER_SETTINGS_DIRECTORY), or "". */
std::string UserSettingsDirectory();
#endif

}	// namespace rb

#endif	// RENKUBENCH_PLATFORM_H
