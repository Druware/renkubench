/**
 * @file Run.h
 * @brief One benchmark run from start to DONE (SPEC §2.3, §5.2, §9).
 *
 * Portable: system access goes through Platform, machine facts and suite
 * manifests are passed in by the front end. Run directory (SPEC §9.1):
 *
 *     <run_root>/runs/<runid>/
 *         log.txt         text log, written at the end (§9.2)
 *         results.jsonl   rows (§5.2), written at the end (THROTTLE_SUSPECT needs all sentinels)
 *         run.json        run facts, ids, sentinel summary, detected facts
 *         ledger.tsv      one line per finished step attempt, appended between steps;
 *                         the record that --resume continues from
 *         raw/            raw child output, <seq>-<bench>-<rep>[.<attempt>].txt
 *         state/          request, detect.txt, plan.tsv, kit.sha256
 *         crashes.txt     syslog excerpts of CRASH steps (only if any)
 *         tmp/            children's working directory, removed at the end
 *         DONE            "OK <time>" or "ABORTED <reason> <time>", written last
 */
#ifndef RENKUBENCH_RUN_H
#define RENKUBENCH_RUN_H

#include "Campaign.h"
#include "KeyValue.h"
#include "Manifest.h"
#include "Plan.h"
#include "Platform.h"
#include "Runner.h"
#include "Settings.h"

#include <cstdio>
#include <string>
#include <vector>

namespace rb {

/** @brief Exit codes of `renkubench run`. */
enum RunExit {
	kExitOk = 0,			///< run completed, DONE = OK
	kExitError = 1,			///< I/O or internal error
	kExitUsage = 2,			///< bad command line
	kExitBusy = 3,			///< lock held or foreign load at start (nothing run)
	kExitRefused = 4,		///< refused: machine_name unset, kit/suite missing, resume not possible
	kExitInterrupted = 5,	///< stopped by a signal, DONE = ABORTED
};

/** @brief What the user asked for. */
struct RunRequest {
	std::vector<std::string> suites;
	std::string tier;
	std::string label;
	bool quiet = false;
	std::string resumeId;	///< non-empty: continue this run instead
	std::string campaign;	///< SPEC §7.1; "" = no campaign
	std::string side;		///< "A" (base) or "B" (candidate); required with a campaign
	std::string overlayDir;	///< SPEC §7.2: candidate libraries for side B's children
	std::string order;		///< campaign order when it is created, default "ABBAAB"
	std::vector<std::string> expect;	///< new campaign: files the patch may change (§7.4)
	bool calibration = false;			///< new campaign: A/A calibration campaign (§8.3)
};

/** @brief Everything a run needs from its surroundings. */
struct RunContext {
	Platform* platform = nullptr;
	Settings settings;
	KeyValueList facts;						///< DetectMachine() output
	std::string kitDir;
	std::vector<SuiteSpec> suites;			///< all available manifests
	std::string appVersion;
	RunnerOptions runnerTuning;				///< timing constants (dirs and regex are set by the run)
	PlanOptions planTuning;					///< settle, warm-up and sentinel lengths
	int64_t settleBetweenUs = 2000000;		///< pause after each timed step (SPEC §6.5)
	SettingsParser parseSettings;			///< reads campaign files (libroot on Haiku)
	FILE* out = stdout;
	FILE* err = stderr;
};

/** @brief Runs (or resumes) one run; returns a RunExit code. */
int ExecuteRun(const RunRequest& request, RunContext& context);

/**
 * @brief Overlay campaign (SPEC §7.2): one run per block in @p request.order
 *        (default A B B A A B), side B's children with the overlay LIBRARY_PATH.
 * @return The first non-OK exit code, or kExitOk.
 */
int ExecuteOverlayCampaign(const RunRequest& request, RunContext& context);

/** @brief "YYYYMMDDTHHMMSSZ" for @p realTimeUs. */
std::string CompactUtc(int64_t realTimeUs);

/** @brief Replaces characters outside [A-Za-z0-9._-] with '_'. */
std::string SafeName(const std::string& text);

}	// namespace rb

#endif	// RENKUBENCH_RUN_H
