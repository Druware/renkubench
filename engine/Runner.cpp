/**
 * @file Runner.cpp
 * @brief Step execution, monitor thread, contamination and crash checks.
 */
#include "Runner.h"

#include "Browser.h"
#include "FileUtil.h"
#include "Process.h"

#include <algorithm>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sstream>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>


namespace rb {

std::atomic<int> Runner::sStop(0);
std::atomic<int> Runner::sChildren[Runner::kMaxChildren];

namespace {

/** @brief Program name of a team's command line ("/boot/x/y -z" -> "y"). */
std::string
ProgramName(const std::string& args)
{
	std::string program = args.substr(0, args.find(' '));
	size_t slash = program.rfind('/');
	return slash == std::string::npos ? program : program.substr(slash + 1);
}


std::string
RawName(const Step& step, int attempt)
{
	char seq[16];
	snprintf(seq, sizeof(seq), "%03d", step.seq);
	std::string name = std::string(seq) + "-" + step.bench + "-" + std::to_string(step.rep);
	if (attempt > 1)
		name += "." + std::to_string(attempt);
	return name + ".txt";
}


bool
ContainsNoCase(const std::string& line, const char* needle)
{
	size_t length = strlen(needle);
	if (line.size() < length)
		return false;
	for (size_t i = 0; i + length <= line.size(); i++) {
		if (strncasecmp(line.c_str() + i, needle, length) == 0)
			return true;
	}
	return false;
}


void
AddUnique(std::vector<std::string>* flags, const std::string& flag)
{
	for (const std::string& existing : *flags) {
		if (existing == flag)
			return;
	}
	flags->push_back(flag);
}

std::string
ReplaceAll(std::string text, const std::string& from, const std::string& to)
{
	size_t pos = 0;
	while ((pos = text.find(from, pos)) != std::string::npos) {
		text.replace(pos, from.size(), to);
		pos += to.size();
	}
	return text;
}


int64_t
TimevalUs(const struct timeval& value)
{
	return static_cast<int64_t>(value.tv_sec) * 1000000 + value.tv_usec;
}


/** @brief fork + execve with stdout/stderr to @p rawFd, stdin /dev/null, cwd @p directory. */
pid_t
Spawn(const std::vector<std::string>& command, char* const* envp, int rawFd,
	const std::string& directory)
{
	std::vector<char*> argv;
	for (const std::string& arg : command)
		argv.push_back(const_cast<char*>(arg.c_str()));
	argv.push_back(nullptr);
	pid_t child = fork();
	if (child == 0) {
		int nullFd = open("/dev/null", O_RDONLY);
		if (nullFd >= 0)
			dup2(nullFd, STDIN_FILENO);
		dup2(rawFd, STDOUT_FILENO);
		dup2(rawFd, STDERR_FILENO);
		if (chdir(directory.c_str()) != 0)
			_exit(126);
		execve(argv[0], argv.data(), envp);
		static const char kMessage[] = "renkubench: exec failed\n";
		ssize_t ignored = write(STDERR_FILENO, kMessage, sizeof(kMessage) - 1);
		(void)ignored;
		_exit(127);
	}
	return child;
}

}	// namespace


const char*
DefaultForeignRegex()
{
	return "(^|/)(cc1|cc1plus|gcc|g\\+\\+|ld|7z|7za|openssl|MiniBrowser|WebProcess"
		"|NetworkProcess|pkgman|haikuporter|jam|make|ninja|stress-ng|bench-a\\.sh"
		"|queue-a\\.sh|bench\\.sh|matrix\\.sh|compile_bench\\.sh|suite\\.sh"
		"|python3(\\.[0-9]+)?)( |$)";
}


Runner::Runner(Platform& platform, const RunnerOptions& options)
	:
	fPlatform(platform),
	fOptions(options)
{
}


Runner::~Runner()
{
	{
		std::lock_guard<std::mutex> lock(fLock);
		fQuit = true;
	}
	fWake.notify_all();
	if (fMonitor.joinable())
		fMonitor.join();
	if (fHaveForeign)
		regfree(&fForeign);
}


bool
Runner::Init(std::string* error)
{
	if (!fOptions.foreignRegex.empty()) {
		int result = regcomp(&fForeign, fOptions.foreignRegex.c_str(),
			REG_EXTENDED | REG_NOSUB);
		if (result != 0) {
			char message[256];
			regerror(result, &fForeign, message, sizeof(message));
			*error = "foreign regex: " + std::string(message);
			return false;
		}
		fHaveForeign = true;
	}
	fMonitor = std::thread(&Runner::_MonitorLoop, this);
	return true;
}


void
Runner::RequestStop()
{
	sStop = 1;
	for (int i = 0; i < kMaxChildren; i++) {
		int child = sChildren[i].load();
		if (child > 0)
			kill(child, SIGKILL);
	}
}


bool
Runner::StopRequested()
{
	return sStop.load() != 0;
}


void
Runner::_TrackChild(int child)
{
	for (int i = 0; i < kMaxChildren; i++) {
		int empty = 0;
		if (sChildren[i].compare_exchange_strong(empty, child))
			return;
	}
}


void
Runner::_ForgetChild(int child)
{
	for (int i = 0; i < kMaxChildren; i++) {
		int expected = child;
		if (sChildren[i].compare_exchange_strong(expected, 0))
			return;
	}
}


void
Runner::ClearStop()
{
	sStop = 0;
}


std::vector<std::string>
Runner::ForeignTeams()
{
	std::vector<std::string> found;
	if (!fHaveForeign)
		return found;
	int32_t self = static_cast<int32_t>(getpid());
	for (const TeamEntry& team : fPlatform.Teams()) {
		bool own = team.id == self;
		for (int i = 0; i < kMaxChildren && !own; i++)
			own = team.id == sChildren[i].load();
		if (own)
			continue;
		if (regexec(&fForeign, team.args.c_str(), 0, nullptr, 0) == 0)
			found.push_back(team.args);
	}
	return found;
}


std::vector<std::string>
Runner::BlankerKills()
{
	std::lock_guard<std::mutex> lock(fLock);
	return fBlankerKills;
}


LedgerEntry
Runner::Run(const Step& step, const std::vector<std::string>& blockFlags)
{
	LedgerEntry entry;
	entry.seq = step.seq;
	entry.kind = StepKindName(step.kind);
	entry.suite = step.suite;
	entry.bench = step.bench;
	entry.rep = step.rep;

	switch (step.kind) {
		case StepKind::kSettle:
			entry.startUs = fPlatform.Now();
			fPlatform.Sleep(step.settleUs);
			entry.durationUs = fPlatform.Now() - entry.startUs;
			entry.note = "settle_s=" + std::to_string(step.settleUs / 1000000);
			_Ledger(entry);
			return entry;
		case StepKind::kSkip:
			entry.flags.push_back("SKIP:" + step.reason);
			entry.startUs = fPlatform.Now();
			_Ledger(entry);
			return entry;
		case StepKind::kIdleCheck:
			return _IdleCheck(step);
		case StepKind::kWarmup:
		case StepKind::kSentinel:
		case StepKind::kBench:
			break;
	}
	return _RunChild(step, blockFlags);
}


LedgerEntry
Runner::_RunChild(const Step& step, const std::vector<std::string>& blockFlags)
{
	bool retryable = step.kind != StepKind::kWarmup;
	LedgerEntry entry;
	for (int attempt = 1; ; attempt++) {
		entry = LedgerEntry();
		entry.seq = step.seq;
		entry.kind = StepKindName(step.kind);
		entry.suite = step.suite;
		entry.bench = step.bench;
		entry.rep = step.rep;
		entry.attempt = attempt;
		entry.flags = blockFlags;
		entry.raw = RawName(step, attempt);

		// Before the timed window: foreign teams (wait up to foreignWaits x foreignWaitUs).
		if (retryable) {
			std::vector<std::string> foreign = ForeignTeams();
			for (int i = 0; i < fOptions.foreignWaits && !foreign.empty()
					&& !StopRequested(); i++) {
				fPlatform.Sleep(fOptions.foreignWaitUs);
				foreign = ForeignTeams();
			}
			if (!foreign.empty()) {
				AddUnique(&entry.flags, "CONTAMINATED");
				entry.note = "foreign before: " + foreign[0];
			}
		}
		std::string rawPath = fOptions.runDir + "/raw/" + entry.raw;
		std::string stem = rawPath.substr(0, rawPath.size() - 4);	// without ".txt"
		int rawFd = open(rawPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (rawFd < 0) {
			entry.note = "cannot create " + rawPath;
			entry.flags.push_back("NO_DATA");
			_Ledger(entry);
			return entry;
		}
		// Browser steps: rb_httpd and a fresh browser profile directory, before the timed
		// window; {port} and {profile} in the command refer to them (SPEC §5.4.6).
		std::vector<std::string> argv = step.argv;
		pid_t httpd = -1;
		std::string profileDir;
		if (step.httpd) {
			std::string note;
			int port = _StartHttpd(stem, &httpd, &note);
			if (port < 0) {
				close(rawFd);
				entry.note = note;
				entry.flags.push_back("NO_DATA");
				_Ledger(entry);
				return entry;
			}
			profileDir = fOptions.tmpDir + "/profile-" + entry.raw.substr(0, entry.raw.size() - 4);
			RemoveTree(profileDir);
			MakeDirectories(profileDir);
			for (std::string& arg : argv)
				arg = ReplaceAll(ReplaceAll(arg, "{port}", std::to_string(port)), "{profile}",
					profileDir);
		}
		int64_t syslogBefore = _SyslogSize();
		size_t blankerBefore = BlankerKills().size();
		// Command lines of the copies (processes one after another, or parallel at once);
		// {i} is the copy number.
		int copies = std::max(1, std::max(step.processes, step.parallel));
		std::vector<std::vector<std::string>> commands;
		for (int i = 1; i <= copies; i++) {
			std::vector<std::string> command;
			for (const std::string& arg : argv)
				command.push_back(ReplaceAll(arg, "{i}", std::to_string(i)));
			commands.push_back(command);
		}
		std::vector<std::string> overrides = fOptions.childEnv;
		overrides.insert(overrides.end(), step.env.begin(), step.env.end());
		std::vector<std::string> environment = EnvironmentWith(overrides);
		std::vector<char*> envp;
		for (std::string& variable : environment)
			envp.push_back(&variable[0]);
		envp.push_back(nullptr);
		{
			std::lock_guard<std::mutex> lock(fLock);
			fTimedOut = false;
			fDeadline = 0;
			fSampleTeam = 0;
			fMemorySamples = 0;
			fMemoryLast = fMemoryPeak = -1;
		}
		bool parallel = step.parallel > 1;
		// Parallel copies write to their own files (merged after the timed window):
		// appends from two teams at the same instant overwrite each other on Haiku.
		std::vector<int> copyFds;
		for (size_t i = 0; parallel && i < commands.size(); i++) {
			copyFds.push_back(open((rawPath + ".copy" + std::to_string(i + 1)).c_str(),
				O_WRONLY | O_CREAT | O_TRUNC, 0644));
		}
		struct rusage usageBefore, usageAfter;
		getrusage(RUSAGE_CHILDREN, &usageBefore);

		// Timed window: spawn, wait. Nothing else happens in this thread.
		entry.startUs = fPlatform.Now();
		{
			std::lock_guard<std::mutex> lock(fLock);
			fDeadline = entry.startUs + static_cast<int64_t>(step.timeoutS) * 1000000;
		}
		bool spawnFailed = false;
		bool waitFailed = false;
		int firstExit = 0, firstSignal = 0;
		std::vector<pid_t> running;
		auto collect = [&](pid_t child) {
			int status = 0;
			bool waited;
			while (!(waited = waitpid(child, &status, 0) == child) && errno == EINTR) {
			}
			_ForgetChild(child);
			if (!waited) {
				waitFailed = true;
				return;
			}
			if (WIFEXITED(status) && WEXITSTATUS(status) != 0 && firstExit == 0)
				firstExit = WEXITSTATUS(status);
			if (WIFSIGNALED(status) && firstSignal == 0)
				firstSignal = WTERMSIG(status);
		};
		for (size_t i = 0; i < commands.size() && !StopRequested(); i++) {
			int outFd = parallel && copyFds[i] >= 0 ? copyFds[i] : rawFd;
			pid_t child = Spawn(commands[i], envp.data(), outFd, fOptions.tmpDir);
			if (child < 0) {
				spawnFailed = true;
				break;
			}
			_TrackChild(child);
			if (step.sampleMemory) {
				std::lock_guard<std::mutex> lock(fLock);
				fSampleTeam = static_cast<int32_t>(child);
				fSampleTicks = 0;
			}
			if (StopRequested())
				kill(child, SIGKILL);
			if (parallel)
				running.push_back(child);
			else
				collect(child);
		}
		for (pid_t child : running)
			collect(child);
		int64_t end = fPlatform.Now();
		getrusage(RUSAGE_CHILDREN, &usageAfter);
		int memorySamples;
		int64_t memoryLast, memoryPeak;
		{
			std::lock_guard<std::mutex> lock(fLock);
			fDeadline = 0;
			fSampleTeam = 0;
			memorySamples = fMemorySamples;
			memoryLast = fMemoryLast;
			memoryPeak = fMemoryPeak;
		}
		// After the timed window: merge the copies' output in copy order.
		for (size_t i = 0; i < copyFds.size(); i++) {
			std::string copyPath = rawPath + ".copy" + std::to_string(i + 1);
			std::string text;
			if (copyFds[i] >= 0)
				close(copyFds[i]);
			ReadFile(copyPath, &text);
			std::string header = "== copy " + std::to_string(i + 1) + "\n";
			ssize_t ignored = write(rawFd, header.data(), header.size());
			ignored = write(rawFd, text.data(), text.size());
			(void)ignored;
			unlink(copyPath.c_str());
		}
		// Browser steps: stop rb_httpd, then append its output, its log, JetStream's
		// report and the memory samples as sections of the raw file (Browser.h).
		if (step.httpd) {
			_StopHttpd(httpd);
			const char* sections[][2] = {{"rb_httpd", ".httpd"}, {"log", ".log"},
				{"report", ".report"}};
			for (const auto& section : sections) {
				std::string text;
				std::string path = stem + section[1];
				if (!ReadFile(path, &text))
					continue;
				if (!text.empty() && text.back() != '\n')
					text += "\n";
				text = BrowserSectionHeader(section[0]) + text;
				ssize_t ignored = write(rawFd, text.data(), text.size());
				(void)ignored;
				unlink(path.c_str());
			}
			RemoveTree(profileDir);
		}
		if (step.sampleMemory) {
			std::string text = BrowserSectionHeader("memory") + "samples="
				+ std::to_string(memorySamples) + " last_bytes=" + std::to_string(memoryLast)
				+ " peak_bytes=" + std::to_string(memoryPeak) + "\n";
			ssize_t ignored = write(rawFd, text.data(), text.size());
			(void)ignored;
		}
		close(rawFd);
		entry.durationUs = end - entry.startUs;
		entry.userUs = TimevalUs(usageAfter.ru_utime) - TimevalUs(usageBefore.ru_utime);
		entry.sysUs = TimevalUs(usageAfter.ru_stime) - TimevalUs(usageBefore.ru_stime);
		entry.exitCode = firstSignal != 0 ? -1 : firstExit;
		entry.signal = firstSignal;

		// After the timed window: status, crash, foreign and blanker checks.
		bool timedOut;
		{
			std::lock_guard<std::mutex> lock(fLock);
			timedOut = fTimedOut;
		}
		if (spawnFailed || waitFailed) {
			entry.note = spawnFailed ? "fork failed" : "waitpid failed";
			AddUnique(&entry.flags, "NO_DATA");
		}
		if (StopRequested()) {
			entry.final = false;
			entry.note = "interrupted";
			_Ledger(entry);
			return entry;
		}
		if (timedOut)
			AddUnique(&entry.flags, "TIMEOUT");
		std::vector<std::string> crashes;
		if (syslogBefore >= 0)
			crashes = _SyslogMatches(syslogBefore);
		else if (entry.note.empty())
			entry.note = "syslog=absent";
		if (!crashes.empty() || (entry.signal != 0 && !timedOut)) {
			AddUnique(&entry.flags, "CRASH");
			std::string excerpt = "== " + std::to_string(step.seq) + " " + step.bench
				+ " #" + std::to_string(step.rep) + " attempt " + std::to_string(attempt)
				+ " exit=" + std::to_string(entry.exitCode) + " signal="
				+ std::to_string(entry.signal) + "\n";
			size_t first = crashes.size() > 10 ? crashes.size() - 10 : 0;
			for (size_t i = first; i < crashes.size(); i++)
				excerpt += crashes[i] + "\n";
			AppendFile(fOptions.runDir + "/crashes.txt", excerpt);
		}
		if (retryable) {
			std::vector<std::string> foreign = ForeignTeams();
			if (!foreign.empty()) {
				AddUnique(&entry.flags, "CONTAMINATED");
				entry.note = "foreign after: " + foreign[0];
			}
		}
		if (BlankerKills().size() != blankerBefore) {
			AddUnique(&entry.flags, "CONTAMINATED");
			entry.note = "screen_blanker killed during the step";
		}

		bool contaminated = false;
		for (const std::string& flag : entry.flags)
			contaminated = contaminated || flag == "CONTAMINATED";
		bool retry = retryable && contaminated && blockFlags.empty()
			&& attempt < fOptions.maxAttempts;
		entry.final = !retry;
		_Ledger(entry);
		if (!retry)
			return entry;
	}
}


int
Runner::_StartHttpd(const std::string& stem, pid_t* httpd, std::string* note)
{
	// rb_httpd gets the engine's environment, not the overlay or JSC options: it is
	// not the system under test. Its output goes to <stem>.httpd until the step ends.
	std::string outPath = stem + ".httpd";
	int outFd = open(outPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (outFd < 0) {
		*note = "cannot create " + outPath;
		return -1;
	}
	std::vector<std::string> command = {fOptions.kitDir + "/rb_httpd", "--root",
		fOptions.kitDir + "/pages", "--shim", fOptions.kitDir + "/pages/renkubench/shim.js",
		"--log", stem + ".log", "--report", stem + ".report", "--port", "0"};
	std::vector<std::string> environment = EnvironmentWith({});
	std::vector<char*> envp;
	for (std::string& variable : environment)
		envp.push_back(&variable[0]);
	envp.push_back(nullptr);
	*httpd = Spawn(command, envp.data(), outFd, fOptions.tmpDir);
	close(outFd);
	if (*httpd < 0) {
		*note = "rb_httpd: fork failed";
		return -1;
	}
	_TrackChild(*httpd);
	// Wait for "rb_httpd listening 127.0.0.1:<port>" (not timed; nothing else runs).
	const char kListening[] = "rb_httpd listening 127.0.0.1:";
	for (int64_t start = fPlatform.Now(); fPlatform.Now() - start < fOptions.httpdStartUs;) {
		std::string text;
		ReadFile(outPath, &text);
		size_t at = text.find(kListening);
		if (at != std::string::npos && text.find('\n', at) != std::string::npos)
			return atoi(text.c_str() + at + sizeof(kListening) - 1);
		int status;
		if (waitpid(*httpd, &status, WNOHANG) == *httpd) {
			_ForgetChild(*httpd);
			*httpd = -1;
			*note = "rb_httpd exited before listening: " + text.substr(0, 200);
			return -1;
		}
		usleep(20000);
	}
	_StopHttpd(*httpd);
	*httpd = -1;
	*note = "rb_httpd did not start listening within "
		+ std::to_string(fOptions.httpdStartUs / 1000000) + " s";
	return -1;
}


void
Runner::_StopHttpd(pid_t httpd)
{
	if (httpd <= 0)
		return;
	kill(httpd, SIGTERM);
	int status;
	for (int i = 0; i < 100; i++) {
		if (waitpid(httpd, &status, WNOHANG) == httpd) {
			_ForgetChild(httpd);
			return;
		}
		usleep(20000);
	}
	kill(httpd, SIGKILL);
	while (waitpid(httpd, &status, 0) < 0 && errno == EINTR) {
	}
	_ForgetChild(httpd);
}


LedgerEntry
Runner::_IdleCheck(const Step& step)
{
	LedgerEntry entry;
	entry.seq = step.seq;
	entry.kind = StepKindName(step.kind);
	entry.suite = step.suite;
	entry.bench = "idle";
	entry.startUs = fPlatform.Now();

	double idle = -1;
	int tries = 0;
	for (tries = 1; tries <= fOptions.idleTries && !StopRequested(); tries++) {
		std::vector<int64_t> before, after;
		int64_t t0 = fPlatform.Now();
		if (!fPlatform.CpuActiveTimes(&before))
			break;
		fPlatform.Sleep(fOptions.idleSampleUs);
		int64_t t1 = fPlatform.Now();
		if (!fPlatform.CpuActiveTimes(&after) || after.size() != before.size()
			|| t1 <= t0)
			break;
		int64_t active = 0;
		for (size_t i = 0; i < before.size(); i++)
			active += after[i] - before[i];
		idle = 100.0 * (1.0 - static_cast<double>(active)
			/ (static_cast<double>(t1 - t0) * before.size()));
		if (idle >= fOptions.idleMinPct)
			break;
		if (tries < fOptions.idleTries)
			fPlatform.Sleep(fOptions.idleRetryUs);
	}
	entry.durationUs = fPlatform.Now() - entry.startUs;
	char note[64];
	if (idle < 0) {
		snprintf(note, sizeof(note), "idle=unreadable");
	} else {
		int used = tries > fOptions.idleTries ? fOptions.idleTries : tries;
		snprintf(note, sizeof(note), "idle=%.1f%% tries=%d", idle, used);
		if (idle < fOptions.idleMinPct)
			entry.flags.push_back("CONTAMINATED");
	}
	entry.note = note;
	_Ledger(entry);
	return entry;
}


void
Runner::_Ledger(const LedgerEntry& entry)
{
	AppendFile(fOptions.runDir + "/ledger.tsv", FormatLedgerLine(entry));
}


void
Runner::_MonitorLoop()
{
	std::unique_lock<std::mutex> lock(fLock);
	auto tick = std::chrono::microseconds(fOptions.monitorTickUs);
	auto next = std::chrono::steady_clock::now() + tick;
	while (!fQuit) {
		// Wake only at the tick: signals (e.g. SIGCHLD when a step's child
		// exits) end a wait early on Haiku, and the monitor must not run
		// extra team scans at the edge of a timed step.
		fWake.wait_until(lock, next);
		if (fQuit)
			break;
		if (std::chrono::steady_clock::now() < next)
			continue;
		next = std::chrono::steady_clock::now() + tick;
		int64_t deadline = fDeadline;
		int32_t sampleTeam = 0;
		if (fSampleTeam > 0 && ++fSampleTicks % std::max(1, fOptions.memoryEveryTicks) == 0)
			sampleTeam = fSampleTeam;
		lock.unlock();

		// Committed memory of a browser child (SPEC §2.3), every memoryEveryTicks ticks.
		int64_t memory = sampleTeam > 0 ? fPlatform.TeamMemoryBytes(sampleTeam) : -1;

		// screen_blanker guard (quirk screen-blanker-stalls-drawing, SPEC §3.5).
		std::vector<std::string> kills;
		for (const TeamEntry& team : fPlatform.Teams()) {
			if (ProgramName(team.args) == "screen_blanker" && fPlatform.KillTeam(team.id)) {
				kills.push_back("t_mono_us=" + std::to_string(fPlatform.Now())
					+ " killed screen_blanker team " + std::to_string(team.id));
			}
		}
		// Step timeout: kill the children's teams.
		bool timedOut = false;
		if (deadline > 0 && fPlatform.Now() > deadline) {
			for (int i = 0; i < kMaxChildren; i++) {
				int child = sChildren[i].load();
				if (child > 0)
					timedOut = fPlatform.KillTeam(child) || timedOut;
			}
		}

		lock.lock();
		if (memory >= 0 && sampleTeam == fSampleTeam) {
			fMemorySamples++;
			fMemoryLast = memory;
			fMemoryPeak = std::max(fMemoryPeak, memory);
		}
		for (const std::string& kill : kills)
			fBlankerKills.push_back(kill);
		if (timedOut && fDeadline == deadline)
			fTimedOut = true;
	}
}


int64_t
Runner::_SyslogSize()
{
	struct stat info;
	if (stat(fPlatform.SyslogPath().c_str(), &info) != 0)
		return -1;
	return info.st_size;
}


std::vector<std::string>
Runner::_SyslogMatches(int64_t offset)
{
	std::vector<std::string> matches;
	std::string text;
	if (!ReadFile(fPlatform.SyslogPath(), &text))
		return matches;
	// A rotated log is shorter than before: read all of the new one.
	if (offset > static_cast<int64_t>(text.size()))
		offset = 0;
	std::istringstream lines(text.substr(static_cast<size_t>(offset)));
	std::string line;
	while (std::getline(lines, line)) {
		for (const char* pattern : {"debug_server", "crash", "segment violation",
				"vm_soft_fault"}) {
			if (ContainsNoCase(line, pattern)) {
				matches.push_back(line);
				break;
			}
		}
	}
	return matches;
}

}	// namespace rb
