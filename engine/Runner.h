/**
 * @file Runner.h
 * @brief Executes plan steps as child processes, with the monitor thread (SPEC §2.3, §2.5, §6.4).
 *
 * During a timed step the engine only waits in waitpid() and the monitor
 * thread wakes every tick (2 s) to list teams (screen_blanker guard) and
 * enforce the step timeout; for steps with sampleMemory it also reads the
 * child's committed memory every memoryEveryTicks ticks (10 s, SPEC §2.3).
 * Browser steps (Step::httpd) get rb_httpd as a second child for each
 * attempt, started and stopped outside the timed window (SPEC §5.4.6). Foreign-team checks, idle checks, crash checks
 * and ledger writes happen before or after the timed window.
 */
#ifndef RENKUBENCH_RUNNER_H
#define RENKUBENCH_RUNNER_H

#include "Plan.h"
#include "Platform.h"
#include "Results.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <regex.h>
#include <string>
#include <thread>
#include <vector>

namespace rb {

/**
 * @brief The default foreign-team regex (POSIX ERE), matched against each team's command line.
 *
 * The Pi harness's list (suite.sh FOREIGN) plus python3 (SPEC R6, Q13).
 */
const char* DefaultForeignRegex();

/** @brief Runner settings; defaults follow SPEC §6.4 and suite.sh. */
struct RunnerOptions {
	std::string runDir;					///< raw/, ledger.tsv, crashes.txt, blanker.txt
	std::string tmpDir;					///< working directory of children
	std::string foreignRegex;			///< ERE; empty disables the guard
	double idleMinPct = 95;
	int idleTries = 6;
	int64_t idleSampleUs = 2000000;
	int64_t idleRetryUs = 10000000;
	int foreignWaits = 3;
	int64_t foreignWaitUs = 20000000;
	int maxAttempts = 3;
	int64_t monitorTickUs = 2000000;
	std::vector<std::string> childEnv;	///< "NAME=value" overrides for children (overlay)
	std::string kitDir;					///< rb_httpd and pages/ for browser steps
	int memoryEveryTicks = 5;			///< memory samples every 5 ticks (10 s)
	int64_t httpdStartUs = 5000000;		///< rb_httpd must be listening within this
};

/** @brief Runs steps; one instance per run. */
class Runner {
public:
	Runner(Platform& platform, const RunnerOptions& options);
	~Runner();

	/**
	 * @brief Compiles the foreign regex and starts the monitor thread.
	 *
	 * The run directory (with raw/) and the tmp directory must exist before
	 * the first Run().
	 */
	bool Init(std::string* error);

	/**
	 * @brief Runs one step: all attempts, each appended to ledger.tsv.
	 * @param blockFlags Flags of the suite block (e.g. CONTAMINATED after a
	 *        failed idle check); rows of the step carry them, and a block
	 *        flag disables retries (as suite.sh).
	 * @return The final attempt's entry. If a stop was requested during the
	 *         step, the entry has final = false and note "interrupted".
	 */
	LedgerEntry Run(const Step& step, const std::vector<std::string>& blockFlags);

	/** @brief Command lines of foreign teams running now (own team and child excluded). */
	std::vector<std::string> ForeignTeams();

	/** @brief screen_blanker kills so far, one text line each. */
	std::vector<std::string> BlankerKills();

	/** @brief Async-signal-safe: stop after the current step and kill its child. */
	static void RequestStop();
	static bool StopRequested();
	/** @brief Clears a stop request (tests; one process may run several runs). */
	static void ClearStop();

private:
	LedgerEntry _RunChild(const Step& step, const std::vector<std::string>& blockFlags);
	/** @brief Starts rb_httpd for a browser step; its port, or -1 with @p note set. */
	int _StartHttpd(const std::string& stem, pid_t* httpd, std::string* note);
	/** @brief Stops rb_httpd (SIGTERM, then SIGKILL after 2 s) and waits for it. */
	void _StopHttpd(pid_t httpd);
	LedgerEntry _IdleCheck(const Step& step);
	void _Ledger(const LedgerEntry& entry);
	void _MonitorLoop();
	int64_t _SyslogSize();
	std::vector<std::string> _SyslogMatches(int64_t offset);

	Platform& fPlatform;
	RunnerOptions fOptions;
	regex_t fForeign;
	bool fHaveForeign = false;

	std::thread fMonitor;
	std::mutex fLock;
	std::condition_variable fWake;
	bool fQuit = false;
	int64_t fDeadline = 0;			///< guarded by fLock
	bool fTimedOut = false;			///< guarded by fLock
	std::vector<std::string> fBlankerKills;	///< guarded by fLock
	int32_t fSampleTeam = 0;		///< guarded by fLock: team whose memory is sampled
	int fSampleTicks = 0;			///< guarded by fLock
	int fMemorySamples = 0;			///< guarded by fLock
	int64_t fMemoryLast = -1;		///< guarded by fLock
	int64_t fMemoryPeak = -1;		///< guarded by fLock

	void _TrackChild(int child);
	void _ForgetChild(int child);

	static const int kMaxChildren = 256;
	static std::atomic<int> sStop;
	static std::atomic<int> sChildren[kMaxChildren];	///< running children, 0 = free slot
};

}	// namespace rb

#endif	// RENKUBENCH_RUNNER_H
