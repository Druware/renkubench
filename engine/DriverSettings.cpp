/**
 * @file DriverSettings.cpp
 * @brief Settings file loading through libroot's driver_settings API (Haiku only).
 */
#include "Settings.h"

#include <FindDirectory.h>
#include <driver_settings.h>

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

namespace rb {

namespace {

/** @brief Adds @p parameter and its children to @p map under @p prefix. */
void
Flatten(const driver_parameter& parameter, const std::string& prefix,
	SettingsMap* map)
{
	std::string key = prefix.empty()
		? std::string(parameter.name) : prefix + "." + parameter.name;
	std::string value;
	for (int i = 0; i < parameter.value_count; i++) {
		if (i > 0)
			value += ' ';
		value += parameter.values[i];
	}
	(*map)[key] = value;
	for (int i = 0; i < parameter.parameter_count; i++)
		Flatten(parameter.parameters[i], key, map);
}


/** @brief Flattens a loaded handle and unloads it. */
bool
FlattenHandle(void* handle, SettingsMap* map)
{
	const driver_settings* settings = get_driver_settings(handle);
	if (settings == nullptr) {
		unload_driver_settings(handle);
		return false;
	}
	for (int i = 0; i < settings->parameter_count; i++)
		Flatten(settings->parameters[i], std::string(), map);
	unload_driver_settings(handle);
	return true;
}

}	// namespace


bool
ParseDriverSettingsText(const std::string& text, SettingsMap* map)
{
	void* handle = parse_driver_settings_string(text.c_str());
	if (handle == nullptr)
		return false;
	return FlattenHandle(handle, map);
}


Settings
LoadSettings()
{
	char directory[B_PATH_NAME_LENGTH];
	std::string path;
	if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, directory,
			sizeof(directory)) == B_OK)
		path = std::string(directory) + "/RenkuBench/settings";

	Settings settings;
	if (path.empty()) {
		settings.status = Settings::FileStatus::kUnreadable;
		return settings;
	}

	// load_driver_settings_file() would not tell a missing file from a
	// broken one, so open it here first.
	int fd = open(path.c_str(), O_RDONLY);
	if (fd < 0) {
		settings.path = path;
		settings.status = errno == ENOENT
			? Settings::FileStatus::kMissing : Settings::FileStatus::kUnreadable;
		return settings;
	}
	void* handle = load_driver_settings_file(fd);
	close(fd);

	SettingsMap map;
	bool ok = handle != nullptr && FlattenHandle(handle, &map);
	if (ok)
		settings = Settings::FromMap(map);
	settings.path = path;
	settings.status = ok
		? Settings::FileStatus::kLoaded : Settings::FileStatus::kUnreadable;
	return settings;
}

}	// namespace rb
