/**
 * @file Plan.h
 * @brief Suites x tier -> the ordered step list of one run (SPEC §2.1, §6.4, §6.5).
 *
 * The whole list is built before the first timed step. Order:
 *   1. settle (full tier only, 60 s, SPEC §6.5)
 *   2. warm-up: `rb_sentinel --threads <ncpu> --seconds 20` (not smoke)
 *   3. per suite: sentinel, idle check, then the benches round-robin
 *      (rep 1 of every bench, then rep 2, ...; SPEC §6.5)
 *   4. closing sentinel
 * Benches that cannot run become skip steps, which produce `SKIP:<reason>`
 * rows without running anything (SPEC §4.3): `kit:missing` (kit program
 * absent), `no-cap:<capability>` (suite or bench `requires` not met), and
 * `no-cap:<program>` (a program outside the kit not found in PATH). A suite
 * without any runnable bench gets no sentinel or idle check.
 */
#ifndef RENKUBENCH_PLAN_H
#define RENKUBENCH_PLAN_H

#include "Manifest.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace rb {

/** @brief What a step does. */
enum class StepKind { kSettle, kWarmup, kSentinel, kIdleCheck, kBench, kSkip };

/** @brief "settle", "warmup", "sentinel", "idle", "bench" or "skip". */
const char* StepKindName(StepKind kind);

/** @brief One step of a run. */
struct Step {
	int seq = 0;				///< 1-based position in the plan
	StepKind kind = StepKind::kBench;
	std::string suite;			///< empty for run-level steps
	std::string bench;			///< bench id; "sentinel" for sentinel steps
	int rep = 0;				///< 1-based rep (sentinel: its index in the run)
	std::string parser;
	std::vector<std::string> argv;	///< child command (warm-up, sentinel, bench)
	int timeoutS = 0;
	int processes = 1;			///< sequential processes per rep (SPEC §5.1)
	int parallel = 1;			///< concurrent copies per rep (SPEC §5.4.4)
	int64_t settleUs = 0;		///< settle steps only
	std::string reason;			///< skip steps only, e.g. "kit:missing", "no-cap:desktop"
	bool httpd = false;			///< start rb_httpd for each attempt (SPEC §5.4.6)
	bool sampleMemory = false;	///< monitor samples the child's committed memory
	std::vector<std::string> env;	///< "NAME=value" for this step's children only
};

/** @brief Inputs of plan building besides the manifests. */
struct PlanOptions {
	std::string tier;
	std::string kitDir;
	std::string tmpDir;
	int cpuCount = 1;
	int64_t fullSettleUs = 60000000;	///< SPEC §6.5
	int warmupS = 20;					///< SPEC §6.5
	int sentinelS = 3;					///< SPEC §6.3
	int sentinelTimeoutS = 60;
	/** Returns true if @p path is an executable file (injected for tests). */
	std::function<bool(const std::string&)> isExecutable;
	/** Full path of a program given without '/', "" if not found (PATH lookup). */
	std::function<std::string(const std::string&)> resolveProgram;
	/** True if capability @p name (desktop, compiler, 7z) is present; unset = all present. */
	std::function<bool(const std::string&)> hasCapability;
};

/**
 * @brief Builds the step list.
 * @return false with @p error set if the tier is unknown or no suite has a
 *         bench in it.
 */
bool BuildPlan(const std::vector<SuiteSpec>& suites, const PlanOptions& options,
	std::vector<Step>* steps, std::string* error);

/** @brief Splits @p command at spaces and substitutes `{kit}` and `{tmp}`. */
std::vector<std::string> ExpandCommand(const std::string& command,
	const std::string& kitDir, const std::string& tmpDir);

/** @brief One line per step (seq, kind, suite, bench, rep, command), for state/plan.tsv. */
std::string FormatPlan(const std::vector<Step>& steps);

}	// namespace rb

#endif	// RENKUBENCH_PLAN_H
