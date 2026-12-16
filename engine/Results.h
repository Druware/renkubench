/**
 * @file Results.h
 * @brief Result rows (SPEC §5.2), the step ledger, throttle flagging (§6.3) and summaries.
 *
 * Portable: no Haiku calls. JSON is written by hand (SPEC §10: no JSON library).
 */
#ifndef RENKUBENCH_RESULTS_H
#define RENKUBENCH_RESULTS_H

#include <cstdint>
#include <string>
#include <vector>

namespace rb {

/** @brief JSON string literal for @p text (quotes included). */
std::string JsonString(const std::string& text);

/** @brief JSON number for @p value; "null" if it is not finite. */
std::string JsonNumber(double value);

/** @brief Run-wide fields repeated in every row (SPEC §5.2). */
struct RowContext {
	std::string run;
	std::string machine;
	std::string arch;
	std::string env;
	std::string kit;
	std::string frontend = "cli";
	std::string tier;
	std::string campaign;	///< "" = null
	std::string side;		///< "" = null
	int block = 0;			///< 0 = null
};

/** @brief One results.jsonl row: one metric of one rep. */
struct Row {
	std::string suite;
	int suiteVersion = 0;
	std::string suiteKit;
	std::string bench;
	std::string metric;
	bool hasValue = false;	///< false: "value": null (no data, skipped)
	double value = 0;
	std::string unit;
	std::string better;
	std::string klass;		///< "verdict" or "info"
	int rep = 0;
	int attempt = 1;
	std::vector<std::string> flags;
	int64_t tMonoUs = 0;

	/** @brief Adds @p flag unless present. */
	void AddFlag(const std::string& flag);
	bool HasFlag(const std::string& flag) const;
};

/**
 * @brief The row as one JSON line (no trailing newline), schema 2.
 *
 * `campaign`, `side` and `block` are null for runs outside a campaign (SPEC §7).
 */
std::string RowToJson(const RowContext& context, const Row& row);

/** @brief Sentinel summary of a run (SPEC §6.3). */
struct ThrottleSummary {
	std::vector<double> sentinelMbps;
	double maxDrift = -1;		///< -1 if there is no sentinel value
	bool throttleSuspect = false;
};

/**
 * @brief Flags rows THROTTLE_SUSPECT (SPEC §6.3, parse.py flag_throttle).
 *
 * Sentinel rows (bench "sentinel" with a value) split the rows into
 * segments. A row is flagged when a sentinel bounding its segment differs
 * from the run's first sentinel by more than @p maxDrift (fraction).
 * Rows before the first sentinel are not flagged.
 */
ThrottleSummary FlagThrottle(std::vector<Row>* rows, double maxDrift);

/** @brief One ledger.tsv line: the record of one finished step attempt. */
struct LedgerEntry {
	int seq = 0;
	std::string kind;
	std::string suite;
	std::string bench;
	int rep = 0;
	int attempt = 1;
	bool final = true;		///< last attempt of this step
	std::string raw;		///< raw file name under raw/, "-" if none
	int64_t durationUs = 0;
	int exitCode = -1;		///< -1 if killed by a signal or not a child
	int signal = 0;
	std::vector<std::string> flags;
	int64_t startUs = 0;	///< system_time() at spawn
	std::string note;
	int64_t userUs = 0;		///< children's user CPU time (rusage), us
	int64_t sysUs = 0;		///< children's system CPU time (rusage), us
};

/** @brief Tab-separated line with a trailing newline. Empty fields are written as "-". */
std::string FormatLedgerLine(const LedgerEntry& entry);

/** @brief Inverse of FormatLedgerLine() (also reads 14-field lines without user/sys); false if malformed. */
bool ParseLedgerLine(const std::string& line, LedgerEntry* entry);

/** @brief n, median, min, max and spread = (max - min) / median (SPEC §9.2). */
struct Summary {
	int n = 0;
	double median = 0, min = 0, max = 0, spread = 0;
};

/** @brief Summary of @p values (n = 0 if empty). */
Summary Summarize(std::vector<double> values);

}	// namespace rb

#endif	// RENKUBENCH_RESULTS_H
