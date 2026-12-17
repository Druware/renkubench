/**
 * @file Compare.h
 * @brief Comparison and verdicts (SPEC §7.4, §8): base side A against candidate side B.
 *
 * Each run is one block (image mode, SPEC §7.3). Per (suite, bench, metric)
 * the pooled valid reps of each side give n, median, min, max and spread;
 * the gain is sign-normalized (positive = better). A metric gets
 * IMPROVEMENT/REGRESSION only if V1-V8 of SPEC §8.3 all hold. Otherwise its
 * label is the first failing condition in this order (all failing
 * conditions are kept in MetricResult::reasons):
 *
 *   1. INCOMPARABLE: <field>   run fingerprint (§8.6) or suite fields differ
 *   2. info / untrusted        V1: class info, or an UNTRUSTED:* flag
 *   3. n<3                     V2: fewer than 3 valid reps on a side
 *   4. blocks<2 (blocks<3 VM)  V3 (§8.5 for vm-hw)
 *   5. THROTTLE, GATE_FAILED, ENV, CLOCK   V7 (suite level)
 *   6. VM-EMULATED             §8.5
 *   7. uncalibrated            V8: no A/A calibration for fingerprint and suite
 *      info (A/A spread)       V8: A/A within-run spread median > 10 %
 *   8. ~                       V4: |gain| <= floor
 *   9. ?                       V5 ranges overlap, or V6 block signs disagree
 *  10. IMPROVEMENT/REGRESSION  ("VM:" prefixed for vm-hw)
 *
 * Identity (§7.4): if side A's or side B's runs differ among themselves the
 * comparison is CONFOUNDED; if A and B have identical identity files it is
 * NO_CHANGE. Either way every IMPROVEMENT/REGRESSION/? becomes "withheld".
 */
#ifndef RENKUBENCH_COMPARE_H
#define RENKUBENCH_COMPARE_H

#include "Manifest.h"
#include "Results.h"
#include "RunData.h"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace rb {

/** @brief Run-level fingerprint fields (SPEC §8.6) as name/value pairs. */
std::vector<std::pair<std::string, std::string>> FingerprintFields(const RunData& run);

/** @brief First 12 hex digits of the sha256 over the fingerprint fields. */
std::string FingerprintId(const RunData& run);

/** @brief Uptime band of SPEC §6.4: "<10min", "10-60min", ">60min" or "unknown". */
std::string UptimeBand(int64_t uptimeUs);

/** @brief compare.py's rule (SPEC §8.1), kept for reference and calibration statistics. */
std::string OldRuleVerdict(const Summary& base, const Summary& candidate,
	const std::string& better, bool throttled, double* gain);

/** @brief One metric's A/A calibration. */
struct CalibrationMetric {
	std::string bench;
	std::string metric;
	int pairs = 0;
	double maxGain = 0;			///< largest A/A |gain| (fraction)
	double floor = 0;			///< 1.5 x maxGain (V8)
	double medianSpread = 0;	///< median within-run spread over the A/A runs
	bool demoted = false;		///< medianSpread > 10 %: info on this machine
	bool aaFlagged = false;		///< compare.py's rule called a verdict on an A/A pair
};

/** @brief A/A calibration of one suite on one fingerprint (SPEC §8.3 V8). */
struct Calibration {
	std::string fingerprint;
	std::string suite;
	int suiteVersion = 0;
	std::string suiteKit;
	std::string tier;
	bool clockChecked = false;
	int pairs = 0;
	std::string runs;			///< "x,y;x2,y2"
	int eligible = 0;			///< verdict-class metrics
	int aaFlagged = 0;			///< of those, flagged by compare.py's rule on an A/A pair
	std::vector<CalibrationMetric> metrics;

	const CalibrationMetric* Find(const std::string& bench, const std::string& metric) const;
};

/**
 * @brief Calibrates @p suite from A/A pairs (each pair: two runs of the same system).
 * @return false with @p error set if a pair's identities differ, fingerprints,
 *         tiers or suite kits differ, or the suite has no rows.
 */
bool Calibrate(const std::vector<std::pair<const RunData*, const RunData*>>& pairs,
	const std::string& suite, Calibration* calibration, std::string* error);

/** @brief Text form of a calibration (tab-separated, `<run_root>/calib/<fingerprint>/<suite>`). */
std::string FormatCalibration(const Calibration& calibration);

/** @brief Inverse of FormatCalibration(). */
bool ParseCalibration(const std::string& text, Calibration* calibration);

/** @brief Options of a comparison. */
struct CompareOptions {
	const std::vector<SuiteSpec>* suites = nullptr;	///< for gates (bench `gate yes`)
	std::string calibDir;		///< "" = no calibration available
	bool timekeeping = false;	///< the patch changes timekeeping (SPEC §6.2 a)
	/**
	 * File names the patch may change (SPEC §7.4, campaign `expect`); when given, a
	 * changed identity file outside the list makes the comparison CONFOUNDED.
	 */
	std::vector<std::string> expectChanged;
	/** Machines with at least one NTP-checked run anywhere (SPEC §6.2 b). */
	std::set<std::string> checkedMachines;
};

/** @brief Result for one metric. */
struct MetricResult {
	std::string suite;
	std::string bench;
	std::string metric;
	std::string unit;
	std::string better;
	std::string klass;
	Summary a, b;
	int blocksA = 0, blocksB = 0;
	bool hasGain = false;
	double gain = 0;			///< sign-normalized, fraction
	double floor = 0;
	std::string label;
	std::vector<std::string> reasons;	///< every condition that blocked a verdict
};

/** @brief Result for one suite. */
struct SuiteResult {
	std::string name;
	std::string refusal;		///< suite-level V7/§8.6 label, "" if none
	std::string calibration;	///< "none", "ok (N pairs)", or why it does not apply
	int aaEligible = 0, aaFlagged = 0;
	bool calibrated = false;
	int flaggedThrottle = 0, flaggedCrash = 0, ignored = 0;
	std::vector<std::string> skipped;	///< "bench #rep SKIP:..." rows
	std::vector<MetricResult> metrics;
};

/** @brief A whole comparison. */
struct Comparison {
	std::vector<const RunData*> a, b;
	std::string incomparable;	///< "INCOMPARABLE: <field>" if the whole comparison is refused
	std::string identity;		///< "", "NO_CHANGE" or "CONFOUNDED: <reason>"
	std::vector<std::string> changedFiles;
	std::string env;			///< env of the runs
	std::vector<std::string> discarded;	///< runs dropped as OVERLAY_NOT_APPLIED (SPEC §8.4)
	std::vector<SuiteResult> suites;
	std::map<std::string, int> labels;		///< label -> count
	std::map<std::string, int> reasons;		///< reason -> count (all metrics)
};

/** @brief Compares side A (base) with side B (candidate). Each run is one block. */
Comparison Compare(const std::vector<const RunData*>& a, const std::vector<const RunData*>& b,
	const CompareOptions& options);

}	// namespace rb

#endif	// RENKUBENCH_COMPARE_H
