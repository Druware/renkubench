/**
 * @file History.h
 * @brief Cross-run history (SPEC §9.4) and the read-only import of shell-harness runs (§11).
 *
 * `<run_root>/history.jsonl`: one line per run with run id, machine, campaign,
 * side, tier, identity and the median of every metric. Never used for
 * verdicts; it shows slow drift of a machine and when its identity changed.
 */
#ifndef RENKUBENCH_HISTORY_H
#define RENKUBENCH_HISTORY_H

#include "RunData.h"

#include <map>
#include <string>
#include <vector>

namespace rb {

/** @brief One history line, as read back. */
struct HistoryEntry {
	int schema = 2;					///< 1: imported shell-harness run
	std::string run;
	std::string machine;
	std::string campaign;
	std::string side;
	std::string tier;
	std::string kit;
	std::string identityId;			///< 12 hex digits over the identity files
	std::map<std::string, std::string> identity;	///< file name -> sha256 prefix
	std::map<std::string, double> medians;			///< "suite/bench/metric" -> median
	std::map<std::string, std::string> suiteKit;	///< suite -> suite_kit_id
};

/** @brief `<run_root>/history.jsonl`. */
std::string HistoryPath(const std::string& runRoot);

/** @brief First 12 hex digits of the sha256 over the sorted "path sha" identity lines. */
std::string IdentityId(const std::map<std::string, std::string>& identity);

/** @brief The history line of @p run (one JSON object, no trailing newline). */
std::string HistoryLine(const RunData& run);

/** @brief Reads history.jsonl; malformed lines are skipped and counted in @p skipped. */
std::vector<HistoryEntry> ReadHistory(const std::string& path, int* skipped);

/**
 * @brief Appends @p run unless its id is already in the history.
 * @return false on a write error; @p added tells whether a line was written.
 */
bool AppendHistory(const std::string& runRoot, const RunData& run, bool* added);

/**
 * @brief Per metric matching @p metricGlob (fnmatch over "suite/bench/metric"),
 *        the medians over time, oldest first (SPEC §9.4; order by run id, whose
 *        UTC timestamp prefix sorts chronologically).
 *
 * A row is marked "identity changed" when its identity id differs from the
 * previous row's, and "suite kit changed" when the suite's kit differs (a
 * different instrument, e.g. the harness's openssl sentinel vs rb_sentinel).
 * For the sentinel metric, a row is marked DRIFT when it differs from the
 * median of up to 5 earlier runs with the same suite kit by more than
 * @p driftLimit (the settings' limits.sentinel_drift_max), which calls for a
 * new calibration.
 */
std::string FormatHistory(const std::vector<HistoryEntry>& entries, const std::string& metricGlob,
	const std::string& machine, double driftLimit);

}	// namespace rb

#endif	// RENKUBENCH_HISTORY_H
