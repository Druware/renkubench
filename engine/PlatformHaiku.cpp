/**
 * @file PlatformHaiku.cpp
 * @brief Haiku implementation of Platform (kernel calls only, no forking).
 */
#include "Platform.h"

#include <FindDirectory.h>
#include <OS.h>
#include <image.h>

#include <climits>
#include <cstdlib>
#include <string>

namespace rb {

int64_t
HaikuPlatform::Now()
{
	return system_time();
}


int64_t
HaikuPlatform::RealTimeUs()
{
	return real_time_clock_usecs();
}


std::vector<TeamEntry>
HaikuPlatform::Teams()
{
	std::vector<TeamEntry> teams;
	int32 cookie = 0;
	team_info info;
	while (get_next_team_info(&cookie, &info) == B_OK) {
		TeamEntry entry;
		entry.id = info.team;
		entry.args = info.args;
		teams.push_back(entry);
	}
	return teams;
}


bool
HaikuPlatform::CpuActiveTimes(std::vector<int64_t>* active)
{
	active->clear();
	system_info system;
	if (get_system_info(&system) != B_OK || system.cpu_count == 0)
		return false;
	std::vector<cpu_info> cpus(system.cpu_count);
	if (get_cpu_info(0, system.cpu_count, cpus.data()) != B_OK)
		return false;
	for (const cpu_info& cpu : cpus)
		active->push_back(cpu.active_time);
	return true;
}


bool
HaikuPlatform::KillTeam(int32_t id)
{
	return kill_team(id) == B_OK;
}


int64_t
HaikuPlatform::TeamMemoryBytes(int32_t id)
{
	// Committed memory as listarea's "alloc." column (perf780's mem.py): ram_size of every area.
	area_info info;
	ssize_t cookie = 0;
	int64_t total = 0;
	bool any = false;
	while (get_next_area_info(id, &cookie, &info) == B_OK) {
		total += info.ram_size;
		any = true;
	}
	return any ? total : -1;
}


std::string
HaikuPlatform::BootId()
{
	// boot_time is the real-time clock minus system_time() at boot; it moves
	// only when the clock is set, which is checked against system_time() too
	// (Run.cpp refuses a resume whose clock went backwards).
	system_info system;
	if (get_system_info(&system) != B_OK)
		return "unknown";
	return std::to_string(system.boot_time / 1000000);
}


std::string
ApplicationDirectory()
{
	int32 cookie = 0;
	image_info info;
	while (get_next_image_info(B_CURRENT_TEAM, &cookie, &info) == B_OK) {
		if (info.type == B_APP_IMAGE) {
			// Started through the bin/renkubench symlink the image path is the
			// link; the kit lives next to the real binary.
			char resolved[PATH_MAX];
			std::string path(realpath(info.name, resolved) != nullptr
				? resolved : info.name);
			size_t slash = path.rfind('/');
			return slash == std::string::npos ? std::string() : path.substr(0, slash);
		}
	}
	return std::string();
}



std::string
UserSettingsDirectory()
{
	char path[B_PATH_NAME_LENGTH];
	if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, path, sizeof(path)) != B_OK)
		return std::string();
	return path;
}

}	// namespace rb
