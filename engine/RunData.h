/**
 * @file RunData.h
 * @brief A finished run as read back for comparison (SPEC §8, §9, §11).
 *
 * Two layouts are read, both read-only:
 * - schema 2: a renkubench run directory (run.json, results.jsonl);
 * - schema 1: a run directory of the Pi shell harness (results.jsonl with
 *   "group" instead of "suite", state/mode.txt, state/hashes.txt,
 *   state/kit.sha256, state/uname.txt, state/sysinfo.txt), imported per
 *   SPEC §11. Facts the harness did not record are declared by the caller
 *   (LoadOptions) or marked unknown; nothing is guessed silently.
 */
#ifndef RENKUBENCH_RUN_DATA_H
#define RENKUBENCH_RUN_DATA_H

#include "Manifest.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace rb {

/** @brief One results row as read back. */
struct ResultRow {
	std::string suite;
	std::string bench;
	std::string metric;
	std::string unit;
	std::string better;
	std::string klass;		///< "verdict" or "info"
	bool hasValue = false;
	double value = 0;
	int rep = 0;
	int attempt = 1;
	std::vector<std::string> flags;

	bool HasFlag(const std::string& flag) const;
	/** @brief True if a flag starts with @p prefix (e.g. "UNTRUSTED:"). */
	bool HasFlagPrefix(const std::string& prefix) const;
};

/** @brief Run-level facts and rows of one run. */
struct RunData {
	std::string id;
	std::string dir;
	int schema = 2;				///< 1: shell harness import, 2: renkubench
	std::string machine;
	std::string arch;
	std::string cpuModel;
	std::string cpuCount;
	std::string ramMib;
	std::string env;			///< bare-metal, vm-hw, vm-emulated, undeclared
	std::string hypervisor;
	std::string acceleration;
	std::string frontend;		///< cli, gui, shell-harness
	std::string mode = "image";	///< image or overlay (SPEC §7.2, §7.3)
	std::string browser;		///< browser fingerprint (SPEC §8.6), "" if none
	std::string tier;
	std::string label;
	std::string appVersion;
	std::string campaign;
	std::string side;
	int block = 0;
	std::string kitId;
	std::string osBuild;
	bool clockChecked = false;
	int64_t uptimeUs = -1;		///< time since boot at start, -1 if unknown
	std::vector<std::string> quirks;
	std::vector<std::string> runFlags;	///< ENV_*, CLOCK_* that apply to every row
	std::map<std::string, std::string> suiteKit;	///< suite -> suite_kit_id
	std::map<std::string, int> suiteVersion;
	/** path -> sha256; overlay runs add "overlay:<library>" -> sha256 of the mapped file */
	std::map<std::string, std::string> identity;
	std::string done;			///< DONE text ("OK ...")
	std::vector<ResultRow> rows;
};

/** @brief Declarations for schema-1 imports and the manifests used to classify rows. */
struct LoadOptions {
	std::string legacyMachine = "legacy";	///< the harness recorded no machine name
	std::string legacyEnv;					///< "" = undeclared (ENV_UNDECLARED)
	const std::vector<SuiteSpec>* suites = nullptr;
};

/**
 * @brief suite_version of a suite as the Pi shell harness ran it (schema-1 imports):
 *        kernel, cpu, draw and compile 1; 0 for any other suite. Fixed in the
 *        importer, independent of the current manifests.
 */
int HarnessSuiteVersion(const std::string& suite);

/**
 * @brief Reads a run directory (schema 2, else schema 1).
 * @return false with @p error set if it is neither or cannot be read.
 */
bool LoadRun(const std::string& dir, const LoadOptions& options, RunData* run,
	std::string* error);

}	// namespace rb

#endif	// RENKUBENCH_RUN_DATA_H
