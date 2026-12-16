/**
 * @file Manifest.h
 * @brief Suite manifests (SPEC §5.1): what a suite runs, per tier.
 *
 * A manifest is a driver_settings file shipped in the package
 * (`suites/<name>`). Layout:
 *
 *     name        kernel
 *     version     1
 *     requires    desktop                      # capabilities (optional)
 *     kit_items   syscall_time ctxbenchTest    # items hashed into suite_kit_id
 *     metric_class { max_latency_us info }      # default class: verdict
 *     bench fork_0 {
 *         parser     fork
 *         timeout_s  120
 *         quick { reps 3; command "{kit}/forkbenchTest 200 0" }
 *         full  { reps 3; command "{kit}/forkbenchTest 500 0" }
 *     }
 *
 * A bench without a block for a tier is not run in that tier. Commands are
 * split at spaces (no shell); `{kit}` and `{tmp}` are substituted.
 */
#ifndef RENKUBENCH_MANIFEST_H
#define RENKUBENCH_MANIFEST_H

#include "Settings.h"

#include <map>
#include <string>
#include <vector>

namespace rb {

/** @brief The tiers of SPEC §5.3, in order. */
const std::vector<std::string>& KnownTiers();

/** @brief One bench in one tier. */
struct TierSpec {
	int reps = 0;
	std::string command;
};

/** @brief One benchmark of a suite. */
struct BenchSpec {
	std::string id;
	std::string parser;
	int timeoutS = 300;
	std::map<std::string, TierSpec> tiers;
};

/** @brief One suite manifest. */
struct SuiteSpec {
	std::string name;
	int version = 0;
	std::vector<std::string> requiredCaps;	///< manifest "requires": capabilities
	std::vector<std::string> kitItems;
	std::map<std::string, std::string> metricClass;
	std::vector<BenchSpec> benches;

	/** @brief "verdict" unless the manifest says otherwise for @p metric. */
	std::string ClassOf(const std::string& metric) const;
};

/**
 * @brief Builds a suite from a parsed manifest.
 * @return false with @p error set if a required field is missing or invalid.
 */
bool SuiteFromTree(const SettingsNode& root, SuiteSpec* suite, std::string* error);

}	// namespace rb

#endif	// RENKUBENCH_MANIFEST_H
