/**
 * @file Settings.cpp
 * @brief Settings defaults and interpretation (portable part).
 */
#include "Settings.h"

#include <algorithm>

namespace rb {

namespace {

/** @brief Defaults from SPEC §3.2 (Q21 run root, Q27 NTP server, §6.3 drift). */
const SettingsMap&
Defaults()
{
	static const SettingsMap defaults = {
		{"run_root", "/boot/home/RenkuBench"},
		{"lock", "/boot/home/bench.lock"},
		{"ntp_server", "pool.ntp.org"},
		{"limits.sentinel_drift_max", "0.02"},
		{"limits.idle_min_pct", "95"},
	};
	return defaults;
}

}	// namespace


Settings::Settings()
	:
	fValues(Defaults())
{
}


const std::vector<std::string>&
Settings::KnownKeys()
{
	static const std::vector<std::string> keys = {
		"machine_name", "environment", "hypervisor", "acceleration", "notes",
		"quirks", "run_root", "lock", "foreign", "identity_extra", "ntp_server",
		"limits.sentinel_drift_max", "limits.idle_min_pct", "browser.jsc_env",
	};
	return keys;
}


Settings
Settings::FromMap(const SettingsMap& map)
{
	Settings settings;
	const std::vector<std::string>& known = KnownKeys();
	for (const auto& entry : map) {
		if (std::find(known.begin(), known.end(), entry.first) != known.end()) {
			settings.fValues[entry.first] = entry.second;
			settings.fFromFile[entry.first] = entry.second;
		} else if (entry.first != "limits" && entry.first != "browser") {
			// "limits" and "browser" themselves are only sections holding their keys.
			settings.fUnknown.push_back(entry.first);
		}
	}
	return settings;
}


std::string
Settings::Get(const std::string& key) const
{
	auto found = fValues.find(key);
	return found == fValues.end() ? std::string() : found->second;
}


std::vector<std::string>
Settings::KeysFromFile() const
{
	std::vector<std::string> keys;
	for (const std::string& key : KnownKeys()) {
		if (fFromFile.count(key) != 0)
			keys.push_back(key);
	}
	return keys;
}


const SettingsNode*
SettingsNode::Find(const std::string& childName) const
{
	for (const SettingsNode& child : children) {
		if (child.name == childName)
			return &child;
	}
	return nullptr;
}


std::string
SettingsNode::Value(const std::string& childName, const std::string& fallback) const
{
	const SettingsNode* child = Find(childName);
	if (child == nullptr || child->values.empty())
		return fallback;
	return child->values[0];
}


const char*
FileStatusName(Settings::FileStatus status)
{
	switch (status) {
		case Settings::FileStatus::kNotLoaded:
			return "not-loaded";
		case Settings::FileStatus::kMissing:
			return "missing";
		case Settings::FileStatus::kLoaded:
			return "loaded";
		case Settings::FileStatus::kUnreadable:
			break;
	}
	return "unreadable";
}

}	// namespace rb
