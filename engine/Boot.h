/**
 * @file Boot.h
 * @brief The boot suite measured from inside (SPEC §5.4.5).
 *
 * `renkubench boot-stamp --install` adds one marked line to the user's
 * UserBootscript that runs the kit helper rb_stamp at every boot; rb_stamp
 * writes "<system_time() us> <boot id>" to `<run_root>/boot/stamp`. The first
 * run in that boot consumes the stamp (renames it to stamp.used-<runid>) and
 * records `session_stamp_s`, `stamp_system_time_us` and, on images with the
 * boot timeline patch, `boot_timeline/<milestone>_s` from the syslog. A stamp
 * from another boot is set aside as stamp.stale-<runid>, never used.
 * `boot-stamp --remove` deletes only lines carrying the marker. Portable.
 */
#ifndef RENKUBENCH_BOOT_H
#define RENKUBENCH_BOOT_H

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rb {

/** @brief The marker that identifies renkubench's UserBootscript line. */
const char* StampMarker();

/** @brief The UserBootscript line that runs rb_stamp (shell, ends with the marker). */
std::string StampLine(const std::string& kitDir, const std::string& stampPath);

/** @brief `<run_root>/boot/stamp`. */
std::string StampPath(const std::string& runRoot);

/**
 * @brief Adds (or updates) the marked line in @p script; other lines are kept.
 *
 * Creates the script with a "#!/bin/sh" header if it does not exist.
 * @param message Receives what was done.
 */
bool InstallStampLine(const std::string& script, const std::string& line, std::string* message);

/**
 * @brief Removes every line carrying the marker; other lines are kept. A script
 *        that renkubench created and that is empty apart from its header is deleted.
 */
bool RemoveStampLine(const std::string& script, std::string* message);

/** @brief The marked lines currently in @p script. */
std::vector<std::string> StampLines(const std::string& script);

/** @brief What a run found in `<run_root>/boot/stamp`. */
struct StampResult {
	std::string status = "none";	///< none, consumed, stale, unreadable
	int64_t systemTimeUs = 0;		///< consumed: system_time() when the session started
	std::string reason;
};

/**
 * @brief Consumes the boot stamp for run @p runId.
 * @param bootId The current boot (Platform::BootId()); a stamp written in
 *        another boot, or one later than @p nowUs, is stale.
 */
StampResult ConsumeStamp(const std::string& runRoot, const std::string& runId,
	const std::string& bootId, int64_t nowUs);

/**
 * @brief `boot_timeline: <name> <us> us (...)` lines of the last boot in @p syslog
 *        (after the last boot loader or kernel banner), in order.
 */
std::vector<std::pair<std::string, int64_t>> ParseBootTimeline(const std::string& syslog);

/** @brief Class of a boot timeline milestone: verdict for loader->kernel->fs milestones. */
std::string BootTimelineClass(const std::string& milestone);

}	// namespace rb

#endif	// RENKUBENCH_BOOT_H
