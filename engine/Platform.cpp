/**
 * @file Platform.cpp
 * @brief POSIX defaults.
 */
#include "Platform.h"

#include <csignal>
#include <ctime>
#include <sys/time.h>

namespace rb {

int64_t
Platform::Now()
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return static_cast<int64_t>(now.tv_sec) * 1000000 + now.tv_nsec / 1000;
}


int64_t
Platform::RealTimeUs()
{
	struct timeval now;
	gettimeofday(&now, nullptr);
	return static_cast<int64_t>(now.tv_sec) * 1000000 + now.tv_usec;
}


void
Platform::Sleep(int64_t us)
{
	if (us <= 0)
		return;
	struct timespec delay;
	delay.tv_sec = us / 1000000;
	delay.tv_nsec = (us % 1000000) * 1000;
	while (nanosleep(&delay, &delay) != 0) {
	}
}


std::vector<TeamEntry>
Platform::Teams()
{
	return {};
}


bool
Platform::CpuActiveTimes(std::vector<int64_t>* active)
{
	active->clear();
	return false;
}


bool
Platform::KillTeam(int32_t id)
{
	return kill(static_cast<pid_t>(id), SIGKILL) == 0;
}


std::string
Platform::SyslogPath()
{
	return "/var/log/syslog";
}


std::string
Platform::BootId()
{
	return "posix";
}

}	// namespace rb
