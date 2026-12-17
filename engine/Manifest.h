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
 *     runnable    yes                          # no: data for compare only (not run yet)
 *     metric_class { max_latency_us info }      # default class: verdict; names may be
 *                                               # fnmatch(3) patterns, first match wins
 *     bench fork_0 {
 *         parser     fork
 *         timeout_s  120
 *         gate       no        # yes: correctness gate (SPEC §5.4.3), not timed for verdicts
 *         processes  1         # k processes one after another per rep (SPEC §5.1);
 *                              # their outputs go to one raw file, the parser keeps the min
 *         parallel   1         # N copies at once per rep, or "ncpu" (SPEC §5.4.4); the
 *                              # step lasts from the first spawn to the last exit; {i} in
 *                              # the command is the copy number 1..N
 *         requires   7z        # capabilities this bench needs: desktop, compiler, 7z,
 *                              # webkitlegacy
 *         httpd      no        # yes: rb_httpd serves the page kit during each rep
 *                              # (SPEC §5.4.6); {port} in the command is its port and
 *                              # {profile} a fresh browser settings directory
 *         memory     no        # yes: the monitor samples the child's committed memory
 *                              # every 10 s (SPEC §2.3)
 *         quick { reps 3; command "{kit}/forkbenchTest 200 0" }
 *         full  { reps 3; command "{kit}/forkbenchTest 500 0" }
 *     }
 *
 * A bench without a block for a tier is not run in that tier. Commands are
 * split at spaces (no shell); `{kit}` and `{tmp}` are substituted. Tiers:
 * smoke, quick, full and browser (SPEC §5.3; only the browser suite has
 * browser blocks).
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
	bool gate = false;
	int processes = 1;
	int parallel = 1;			///< 0 = one copy per CPU ("ncpu")
	std::vector<std::string> requiredCaps;	///< bench "requires": capabilities
	bool httpd = false;			///< rb_httpd serves the page kit during each rep
	bool memory = false;		///< sample the child's committed memory (monitor)
	std::map<std::string, TierSpec> tiers;
};

/** @brief One suite manifest. */
struct SuiteSpec {
	std::string name;
	int version = 0;
	std::vector<std::string> requiredCaps;	///< manifest "requires": capabilities
	std::vector<std::string> kitItems;
	bool runnable = true;	///< false: manifest is data for compare only
	/** metric pattern -> "verdict" or "info", in manifest order */
	std::vector<std::pair<std::string, std::string>> metricClass;
	std::vector<BenchSpec> benches;

	/** @brief Class of the first metric_class pattern matching @p metric, else "verdict". */
	std::string ClassOf(const std::string& metric) const;
};

/**
 * @brief Builds a suite from a parsed manifest.
 * @return false with @p error set if a required field is missing or invalid.
 */
bool SuiteFromTree(const SettingsNode& root, SuiteSpec* suite, std::string* error);

}	// namespace rb

#endif	// RENKUBENCH_MANIFEST_H
