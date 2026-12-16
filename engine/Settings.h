/**
 * @file Settings.h
 * @brief The user-edited settings file (SPEC §3.2).
 *
 * The file is in Haiku's driver_settings format and is parsed by libroot
 * (DriverSettings.cpp, Haiku only). Parsing yields a flat map, e.g.
 * `limits.idle_min_pct` for a value inside `limits { }`; the interpretation
 * of that map (known keys, defaults, unknown keys) is here and is portable.
 */
#ifndef RENKUBENCH_SETTINGS_H
#define RENKUBENCH_SETTINGS_H

#include <map>
#include <string>
#include <vector>

namespace rb {

/**
 * @brief Flat view of a driver_settings file.
 *
 * Key: parameter name, with parent names joined by '.'. Value: the
 * parameter's values joined by single spaces (a parameter without values
 * maps to ""). A repeated parameter keeps its last occurrence.
 */
typedef std::map<std::string, std::string> SettingsMap;

/**
 * @brief One driver_settings parameter with its values and sub-parameters.
 *
 * Unlike SettingsMap this keeps repeated parameters and their order, which
 * suite manifests need (one `bench` block per benchmark).
 */
struct SettingsNode {
	std::string name;
	std::vector<std::string> values;
	std::vector<SettingsNode> children;

	/** @brief First child named @p childName, or nullptr. */
	const SettingsNode* Find(const std::string& childName) const;
	/** @brief First value of child @p childName, or @p fallback. */
	std::string Value(const std::string& childName,
		const std::string& fallback = std::string()) const;
};

/** @brief Settings with defaults applied. */
class Settings {
public:
	/** @brief Where the file was looked for and what happened. */
	enum class FileStatus { kNotLoaded, kMissing, kLoaded, kUnreadable };

	Settings();

	/**
	 * @brief Builds settings from a parsed file; known keys override defaults.
	 *
	 * Keys not in the known list are kept in UnknownKeys() (typos must not
	 * be silently ignored).
	 */
	static Settings FromMap(const SettingsMap& map);

	/** @brief The known keys in output order (see SPEC §3.2). */
	static const std::vector<std::string>& KnownKeys();

	/** @brief Value of a known key (default if not in the file, "" if neither). */
	std::string Get(const std::string& key) const;

	/** @brief Known keys that were present in the file, in KnownKeys() order. */
	std::vector<std::string> KeysFromFile() const;

	/** @brief Keys in the file that are not known, sorted. */
	const std::vector<std::string>& UnknownKeys() const { return fUnknown; }

	std::string path;
	FileStatus status = FileStatus::kNotLoaded;

private:
	SettingsMap fValues;		///< defaults overlaid with the file's known keys
	SettingsMap fFromFile;		///< the file's known keys only
	std::vector<std::string> fUnknown;
};

/** @brief "not-loaded", "missing", "loaded" or "unreadable". */
const char* FileStatusName(Settings::FileStatus status);

#ifdef __HAIKU__
/**
 * @brief Parses driver_settings text with libroot's parse_driver_settings_string().
 * @return false if libroot cannot parse it.
 */
bool ParseDriverSettingsText(const std::string& text, SettingsMap* map);

/**
 * @brief Parses driver_settings text into a tree (root node without name).
 * @return false if libroot cannot parse it.
 */
bool ParseDriverSettingsTree(const std::string& text, SettingsNode* root);

/**
 * @brief Loads `~/config/settings/RenkuBench/settings`
 *        (find_directory(B_USER_SETTINGS_DIRECTORY)).
 *
 * A missing file is not an error: status kMissing, defaults apply.
 */
Settings LoadSettings();
#endif

}	// namespace rb

#endif	// RENKUBENCH_SETTINGS_H
