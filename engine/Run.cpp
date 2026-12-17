/**
 * @file Run.cpp
 * @brief Run orchestration: checks, lock, plan, steps, rows, run.json, log, DONE.
 */
#include "Run.h"

#include "Boot.h"
#include "Browser.h"
#include "FileUtil.h"
#include "History.h"
#include "Json.h"
#include "KitInfo.h"
#include "Lock.h"
#include "Ntp.h"
#include "Overlay.h"
#include "Parsers.h"
#include "Process.h"
#include "Results.h"
#include "RunData.h"
#include "Sha256.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <climits>
#include <cstdlib>
#include <ctime>
#include <map>
#include <set>
#include <sstream>
#include <unistd.h>

namespace rb {

namespace {

/** @brief suite_version recorded for sentinel rows. */
const int kSentinelVersion = 1;

std::string
IsoUtc(int64_t realTimeUs)
{
	time_t seconds = static_cast<time_t>(realTimeUs / 1000000);
	struct tm parts;
	gmtime_r(&seconds, &parts);
	char buffer[32];
	strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &parts);
	return buffer;
}


std::string
Join(const std::vector<std::string>& items, const char* separator)
{
	std::string text;
	for (size_t i = 0; i < items.size(); i++)
		text += (i > 0 ? separator : "") + items[i];
	return text;
}


std::vector<std::string>
Words(const std::string& text)
{
	std::vector<std::string> words;
	std::istringstream stream(text);
	std::string word;
	while (stream >> word)
		words.push_back(word);
	return words;
}


std::string
Fact(const RunContext& context, const char* key)
{
	const std::string* value = context.facts.Find(key);
	return value == nullptr ? std::string() : *value;
}


std::string
Seconds(int64_t us)
{
	char buffer[32];
	snprintf(buffer, sizeof(buffer), "%.2f", us / 1e6);
	return buffer;
}


std::string
Number(double value)
{
	char buffer[32];
	snprintf(buffer, sizeof(buffer), "%.6g", value);
	return buffer;
}


/** @brief Next 4-digit run sequence number: one more than the largest in runs/. */
int
NextSequence(const std::string& runsDir)
{
	int largest = 0;
	for (const std::string& name : ListNames(runsDir)) {
		size_t dash = name.find('-');
		if (dash != std::string::npos && name.size() > dash + 4)
			largest = std::max(largest, atoi(name.substr(dash + 1, 4).c_str()));
	}
	return largest + 1;
}


/** @brief Boot ids match: numeric ids within 2 s (clock adjustments), others exactly. */
bool
SameBoot(const std::string& a, const std::string& b)
{
	char* endA;
	char* endB;
	long long numberA = strtoll(a.c_str(), &endA, 10);
	long long numberB = strtoll(b.c_str(), &endB, 10);
	if (!a.empty() && !b.empty() && *endA == '\0' && *endB == '\0')
		return llabs(numberA - numberB) <= 2;
	return a == b;
}


/** @brief State of one run while it executes. */
struct RunState {
	std::string id;
	std::string dir;
	std::string label;
	std::string tier;
	std::string campaign;
	std::string side;
	int block = 0;
	std::vector<std::string> suiteNames;
	std::vector<const SuiteSpec*> suites;
	std::string browser;			///< browser fingerprint, "" without the browser suite
	std::vector<std::string> jscEnv;	///< JSC options for the browser children
	std::string kitSha256;
	std::string kitId;
	std::map<std::string, std::string> suiteKit;	///< suite -> suite_kit_id
	std::string sentinelKit;
	std::vector<std::string> runFlags;
	// Clock check (SPEC §6.2).
	std::string clockStatus = "unchecked";
	std::string clockReason = "not started";
	std::string ntpServer;
	std::string ntpAddress;
	bool haveNtpStart = false;
	NtpPoint ntpStart;
	NtpPoint ntpEnd;
	double clockRatio = 0;
	bool clockSkew = false;
	// Campaign (SPEC §7.1).
	Campaign campaignData;
	std::string campaignPath;
	// Boot stamp (SPEC §5.4.5).
	StampResult stamp;
	std::vector<std::pair<std::string, int64_t>> bootTimeline;
	// Overlay mode (SPEC §7.2).
	std::string overlayDir;		///< realpath of the overlay directory, "" = image mode
	OverlayCheck overlay;
	RowContext rowContext;
	std::vector<Step> plan;
	std::vector<LedgerEntry> entries;		///< final entry per executed step, plan order
	std::vector<Row> rows;
	std::vector<std::string> blockNotes;	///< suite blocks flagged CONTAMINATED
	std::string lockPath;
	std::string lockOwner;
	int64_t startUs = 0;
	int64_t startRealUs = 0;
	bool resumed = false;
};


class RunExecutor {
public:
	RunExecutor(const RunRequest& request, RunContext& context)
		:
		fRequest(request),
		fContext(context),
		fPlatform(*context.platform)
	{
	}

	int Execute();

private:
	int _Prepare();
	int _PrepareResume();
	bool _BuildPlan(std::string* error);
	int _Steps(Runner& runner, bool* interrupted);
	void _AddRows(const Step& step, const LedgerEntry& entry);
	bool _ProbeOverlay(const RunnerOptions& options);
	int _PrepareCampaign();
	void _RecordCampaign(const RunData& run);
	void _BootRows();
	void _ClockStart();
	std::string _ClockJson() const;
	void _ClockEnd();
	void _Finish(const ThrottleSummary& throttle, Runner& runner, bool interrupted);
	std::string _BrowserJson();
	std::string _RunJson(const ThrottleSummary& throttle, const std::string& done,
		int64_t endUs, int64_t endRealUs);
	std::string _Log(const ThrottleSummary& throttle, Runner& runner,
		const std::string& done, int64_t endUs, int64_t endRealUs);
	void _Print(const char* format, ...) __attribute__((format(printf, 2, 3)));
	void _Error(const std::string& message);

	const RunRequest& fRequest;
	RunContext& fContext;
	Platform& fPlatform;
	RunState fState;
	std::map<int, LedgerEntry> fDone;		///< resume: final entries by seq
};


void
RunExecutor::_Print(const char* format, ...)
{
	if (fRequest.quiet)
		return;
	va_list args;
	va_start(args, format);
	vfprintf(fContext.out, format, args);
	va_end(args);
	fflush(fContext.out);
}


void
RunExecutor::_Error(const std::string& message)
{
	fprintf(fContext.err, "renkubench: %s\n", message.c_str());
}


int
RunExecutor::Execute()
{
	const Settings& settings = fContext.settings;
	if (settings.Get("machine_name").empty()) {
		_Error("machine_name is not set. Add a line \"machine_name <name>\" to "
			+ (settings.path.empty() ? std::string("the settings file") : settings.path)
			+ " (SPEC §3.2).");
		return kExitRefused;
	}
	if (!ReadFile(fContext.kitDir + "/kit.sha256", &fState.kitSha256)) {
		_Error("kit not found: " + fContext.kitDir + "/kit.sha256");
		return kExitRefused;
	}
	fState.kitId = KitId(fState.kitSha256);
	std::vector<std::string> missing;
	fState.sentinelKit = SuiteKitId(fState.kitSha256, {"rb_sentinel"}, &missing);
	if (!missing.empty()) {
		_Error("kit has no rb_sentinel");
		return kExitRefused;
	}

	int result = fRequest.resumeId.empty() ? _Prepare() : _PrepareResume();
	if (result != kExitOk)
		return result;

	// Lock, then the foreign-load guard (SPEC §2.3): both refuse with BUSY.
	fState.lockPath = settings.Get("lock");
	fState.lockOwner = "renkubench run=" + fState.id + " pid=" + std::to_string(getpid())
		+ " " + IsoUtc(fPlatform.RealTimeUs());
	std::string holder;
	LockResult lock = AcquireLock(fState.lockPath, fState.lockOwner, &holder);
	if (lock == LockResult::kBusy) {
		fprintf(fContext.out, "BUSY: %s held by %s\n", fState.lockPath.c_str(),
			holder.empty() ? "(no owner file)" : holder.c_str());
		return kExitBusy;
	}
	if (lock == LockResult::kError) {
		_Error("lock: " + holder);
		return kExitError;
	}

	RunnerOptions options = fContext.runnerTuning;
	options.runDir = fState.dir;
	options.tmpDir = fState.dir + "/tmp";
	options.foreignRegex = DefaultForeignRegex();
	std::string extra = settings.Get("foreign");
	if (!extra.empty())
		options.foreignRegex = "(" + options.foreignRegex + ")|(" + extra + ")";
	options.idleMinPct = atof(settings.Get("limits.idle_min_pct").c_str());
	options.kitDir = fContext.kitDir;
	if (!fState.overlayDir.empty() && fState.side == "B") {
		// Only the children get the overlay; the engine uses the system libraries (SPEC §2.5).
		options.childEnv.push_back("LIBRARY_PATH="
			+ OverlayLibraryPath(fState.overlayDir, getenv("LIBRARY_PATH")));
	}

	int exitCode;
	{
		Runner runner(fPlatform, options);
		std::string error;
		if (!runner.Init(&error)) {
			_Error(error);
			ReleaseLock(fState.lockPath, fState.lockOwner);
			return kExitError;
		}
		std::vector<std::string> foreign = runner.ForeignTeams();
		if (!foreign.empty()) {
			fprintf(fContext.out, "BUSY: foreign load: %s\n", foreign[0].c_str());
			ReleaseLock(fState.lockPath, fState.lockOwner);
			return kExitBusy;
		}
		if (!MakeDirectories(fState.dir + "/raw") || !MakeDirectories(fState.dir + "/state")
			|| !MakeDirectories(options.tmpDir)) {
			_Error("cannot create " + fState.dir);
			ReleaseLock(fState.lockPath, fState.lockOwner);
			return kExitError;
		}
		unlink((fState.dir + "/DONE").c_str());
		if (!fState.resumed) {
			std::string request = "suites=" + Join(fState.suiteNames, ",") + "\ntier="
				+ fState.tier + "\nlabel=" + fState.label + "\ncampaign=" + fState.campaign
				+ "\nside=" + fState.side + "\nblock=" + std::to_string(fState.block)
				+ "\noverlay_dir=" + fState.overlayDir
				+ "\nboot_id="
				+ fPlatform.BootId() + "\nstart_us=" + std::to_string(fState.startUs)
				+ "\nstart_real_us=" + std::to_string(fState.startRealUs) + "\n";
			WriteFile(fState.dir + "/state/request", request);
			WriteFile(fState.dir + "/state/detect.txt", fContext.facts.Format());
			WriteFile(fState.dir + "/state/plan.tsv", FormatPlan(fState.plan));
			WriteFile(fState.dir + "/state/kit.sha256", fState.kitSha256);
		}
		_Print("run %s%s: %zu steps, tier %s, suites %s\n", fState.id.c_str(),
			fState.resumed ? " (resumed)" : "", fState.plan.size(), fState.tier.c_str(),
			Join(fState.suiteNames, ",").c_str());

		if (!fState.overlayDir.empty() && !_ProbeOverlay(options)) {
			fState.runFlags.push_back("OVERLAY_NOT_APPLIED");
			_Print("OVERLAY_NOT_APPLIED: %s\n", fState.overlay.problem.c_str());
		}
		_BootRows();
		_ClockStart();
		bool interrupted = false;
		exitCode = _Steps(runner, &interrupted);
		_ClockEnd();
		ThrottleSummary throttle = FlagThrottle(&fState.rows,
			atof(settings.Get("limits.sentinel_drift_max").c_str()));
		_Finish(throttle, runner, interrupted);
	}
	ReleaseLock(fState.lockPath, fState.lockOwner);

	// After the run, outside any timed window: history (SPEC §9.4) and campaign (§7.1).
	RunData finished;
	std::string loadError;
	if (LoadRun(fState.dir, LoadOptions(), &finished, &loadError)) {
		bool added;
		if (!AppendHistory(settings.Get("run_root"), finished, &added))
			_Error("cannot append to " + HistoryPath(settings.Get("run_root")));
		if (!fState.campaign.empty())
			_RecordCampaign(finished);
	} else
		_Error("cannot read back the run for history and campaign: " + loadError);

	if (fRequest.quiet)
		fprintf(fContext.out, "%s %s\n", fState.dir.c_str(),
			exitCode == kExitOk ? "OK" : "ABORTED");
	return exitCode;
}


int
RunExecutor::_Prepare()
{
	fState.suiteNames = fRequest.suites;
	fState.tier = fRequest.tier;
	fState.label = SafeName(fRequest.label);
	if (!fRequest.campaign.empty()) {
		if (fRequest.side != "A" && fRequest.side != "B") {
			_Error("--campaign needs --side A or --side B");
			return kExitUsage;
		}
		fState.campaign = SafeName(fRequest.campaign);
		fState.side = fRequest.side;
	} else if (!fRequest.side.empty()) {
		_Error("--side needs --campaign");
		return kExitUsage;
	}
	if (!fRequest.overlayDir.empty()) {
		char resolved[PATH_MAX];
		if (fState.campaign.empty()) {
			_Error("--overlay-dir needs --campaign");
			return kExitUsage;
		}
		if (realpath(fRequest.overlayDir.c_str(), resolved) == nullptr
			|| OverlayLibraryNames(resolved).empty()) {
			_Error("overlay directory " + fRequest.overlayDir + " is missing or has no lib*.so*");
			return kExitRefused;
		}
		fState.overlayDir = resolved;
	}
	fState.startUs = fPlatform.Now();
	fState.startRealUs = fPlatform.RealTimeUs();
	std::string runsDir = fContext.settings.Get("run_root") + "/runs";
	if (!MakeDirectories(runsDir)) {
		_Error("cannot create " + runsDir);
		return kExitError;
	}
	char sequence[8];
	snprintf(sequence, sizeof(sequence), "%04d", NextSequence(runsDir) % 10000);
	fState.id = CompactUtc(fState.startRealUs) + "-" + sequence + "-"
		+ SafeName(fContext.settings.Get("machine_name")) + "-" + fState.label;
	fState.dir = runsDir + "/" + fState.id;
	if (!fState.campaign.empty()) {
		int result = _PrepareCampaign();
		if (result != kExitOk)
			return result;
	}
	std::string error;
	if (!_BuildPlan(&error)) {
		_Error(error);
		return kExitRefused;
	}
	return kExitOk;
}


int
RunExecutor::_PrepareResume()
{
	fState.resumed = true;
	fState.id = fRequest.resumeId;
	fState.dir = fContext.settings.Get("run_root") + "/runs/" + fState.id;
	std::string request;
	if (fState.id.find('/') != std::string::npos
		|| !ReadFile(fState.dir + "/state/request", &request)) {
		_Error("no run " + fState.id + " to resume");
		return kExitRefused;
	}
	std::string done;
	if (ReadFile(fState.dir + "/DONE", &done) && done.compare(0, 2, "OK") == 0) {
		_Error("run " + fState.id + " is already complete");
		return kExitRefused;
	}
	std::map<std::string, std::string> fields;
	std::istringstream lines(request);
	std::string line;
	while (std::getline(lines, line)) {
		size_t equals = line.find('=');
		if (equals != std::string::npos)
			fields[line.substr(0, equals)] = line.substr(equals + 1);
	}
	if (!SameBoot(fields["boot_id"], fPlatform.BootId())) {
		_Error("run " + fState.id + " was started in another boot; a reboot ends a run "
			"(SPEC §2.3)");
		return kExitRefused;
	}
	std::string suites = fields["suites"];
	std::replace(suites.begin(), suites.end(), ',', ' ');
	fState.suiteNames = Words(suites);
	fState.tier = fields["tier"];
	fState.label = fields["label"];
	fState.campaign = fields["campaign"];
	fState.side = fields["side"];
	fState.overlayDir = fields["overlay_dir"];
	fState.block = atoi(fields["block"].c_str());
	fState.startUs = strtoll(fields["start_us"].c_str(), nullptr, 10);
	fState.startRealUs = strtoll(fields["start_real_us"].c_str(), nullptr, 10);

	std::string error;
	std::string savedPlan;
	if (!_BuildPlan(&error)) {
		_Error(error);
		return kExitRefused;
	}
	if (!ReadFile(fState.dir + "/state/plan.tsv", &savedPlan)
		|| savedPlan != FormatPlan(fState.plan)) {
		_Error("the plan of run " + fState.id + " differs from what this version and "
			"kit would run; it cannot be resumed");
		return kExitRefused;
	}

	if (!fState.campaign.empty()) {
		int result = _PrepareCampaign();
		if (result != kExitOk)
			return result;
	}

	std::string ledger;
	ReadFile(fState.dir + "/ledger.tsv", &ledger);
	std::istringstream ledgerLines(ledger);
	int64_t lastStart = 0;
	while (std::getline(ledgerLines, line)) {
		LedgerEntry entry;
		if (!ParseLedgerLine(line, &entry))
			continue;
		lastStart = std::max(lastStart, entry.startUs);
		if (entry.final)
			fDone[entry.seq] = entry;
	}
	if (fPlatform.Now() < lastStart) {
		_Error("system_time() is behind the run's last step; this is another boot");
		return kExitRefused;
	}
	return kExitOk;
}


bool
RunExecutor::_BuildPlan(std::string* error)
{
	for (const std::string& name : fState.suiteNames) {
		const SuiteSpec* found = nullptr;
		for (const SuiteSpec& suite : fContext.suites) {
			if (suite.name == name)
				found = &suite;
		}
		if (found == nullptr) {
			*error = "unknown suite '" + name + "'";
			return false;
		}
		if (!found->runnable) {
			*error = "suite '" + name + "' is not run yet (its manifest is data for compare "
				"until the engine supports it)";
			return false;
		}
		std::vector<std::string> missing;
		std::string id = SuiteKitId(fState.kitSha256, found->kitItems, &missing);
		fState.suiteKit[name] = id.empty() ? "incomplete" : id;
		fState.suites.push_back(found);
	}
	std::vector<SuiteSpec> selected;
	bool browser = false;
	for (const SuiteSpec* suite : fState.suites) {
		selected.push_back(*suite);
		browser = browser || suite->name == "browser";
	}
	if (browser) {
		// SPEC §5.4.6, §8.6: JSC options (environment of the browser children only) and the
		// engine are part of the browser fingerprint; the WebKit libraries are part of the
		// identity, as they are what a WebKit patch changes.
		std::vector<std::string> bad;
		fState.jscEnv = JscEnvironment(fContext.settings.Get("browser.jsc_env"), &bad);
		if (!bad.empty()) {
			*error = "browser.jsc_env: '" + bad[0] + "' is not a JSC option (JSC_<name>=<value>)";
			return false;
		}
		fState.browser = BrowserFingerprint(Fact(fContext, "arch"), fState.jscEnv);
		for (const char* library : {"cap.webkitlegacy", "cap.javascriptcore"}) {
			std::string path = Fact(fContext, library), hex;
			if (!path.empty() && path != "absent")
				fContext.facts.Add("identity." + path, Sha256File(path, &hex) ? hex : "unreadable");
		}
	}

	PlanOptions options = fContext.planTuning;
	options.tier = fState.tier;
	options.kitDir = fContext.kitDir;
	options.tmpDir = fState.dir + "/tmp";
	options.cpuCount = std::max(1, atoi(Fact(fContext, "cpu.count").c_str()));
	options.isExecutable = IsExecutableFile;
	options.resolveProgram = FindInPath;
	// Capabilities (SPEC §2.4, §3.2) from the detected facts.
	options.hasCapability = [this](const std::string& name) {
		if (name == "desktop")
			return Fact(fContext, "desktop") == "up";
		if (name == "compiler")
			return !Fact(fContext, "cap.gcc").empty() && Fact(fContext, "cap.gcc") != "absent";
		if (name == "7z")
			return !Fact(fContext, "cap.7z").empty() && Fact(fContext, "cap.7z") != "absent";
		if (name == "webkitlegacy") {
			return !Fact(fContext, "cap.webkitlegacy").empty()
				&& Fact(fContext, "cap.webkitlegacy") != "absent";
		}
		return false;
	};
	if (!BuildPlan(selected, options, &fState.plan, error))
		return false;
	for (Step& step : fState.plan) {
		if (step.suite == "browser" && step.kind == StepKind::kBench)
			step.env = fState.jscEnv;
	}

	fState.rowContext.run = fState.id;
	fState.rowContext.machine = fContext.settings.Get("machine_name");
	fState.rowContext.arch = Fact(fContext, "arch");
	fState.rowContext.env = Fact(fContext, "env");
	fState.rowContext.kit = fState.kitId;
	fState.rowContext.tier = fState.tier;
	fState.rowContext.campaign = fState.campaign;
	fState.rowContext.side = fState.side;
	fState.rowContext.block = fState.block;
	fState.runFlags = Words(Fact(fContext, "env.flags"));
	// CLOCK_UNCHECKED or CLOCK_SKEW is added at the end (_ClockEnd).
	return true;
}


int
RunExecutor::_Steps(Runner& runner, bool* interrupted)
{
	std::map<std::string, std::vector<std::string>> blockFlags;
	size_t total = fState.plan.size();
	for (const Step& step : fState.plan) {
		if (Runner::StopRequested()) {
			*interrupted = true;
			break;
		}
		LedgerEntry entry;
		auto done = fDone.find(step.seq);
		bool fresh = done == fDone.end();
		if (fresh) {
			entry = runner.Run(step, blockFlags[step.suite]);
			if (!entry.final) {
				*interrupted = true;
				break;
			}
		} else
			entry = done->second;

		if (step.kind == StepKind::kIdleCheck
			&& std::find(entry.flags.begin(), entry.flags.end(), "CONTAMINATED")
				!= entry.flags.end()) {
			blockFlags[step.suite] = {"CONTAMINATED"};
			fState.blockNotes.push_back(step.suite + ": " + entry.note);
		}
		fState.entries.push_back(entry);
		size_t rowsBefore = fState.rows.size();
		_AddRows(step, entry);

		std::string headline;
		if (fState.rows.size() > rowsBefore) {
			const Row& row = fState.rows[rowsBefore];
			headline = row.metric + "="
				+ (row.hasValue ? Number(row.value) : std::string("null"));
		} else
			headline = entry.note;
		_Print("[%03d/%03zu] %-8s %-14s #%d  %ss exit=%d%s%s  %s%s\n", step.seq, total,
			step.suite.empty() ? "-" : step.suite.c_str(),
			step.bench.empty() ? StepKindName(step.kind) : step.bench.c_str(), step.rep,
			Seconds(entry.durationUs).c_str(), entry.exitCode,
			entry.flags.empty() ? "" : " ", Join(entry.flags, ",").c_str(),
			headline.c_str(), fresh ? "" : " (done before resume)");

		bool timed = step.kind == StepKind::kBench || step.kind == StepKind::kSentinel;
		if (fresh && timed)
			fPlatform.Sleep(fContext.settleBetweenUs);
	}
	return *interrupted ? kExitInterrupted : kExitOk;
}


void
RunExecutor::_AddRows(const Step& step, const LedgerEntry& entry)
{
	Row base;
	base.bench = step.bench;
	base.rep = step.rep;
	base.attempt = entry.attempt;
	base.tMonoUs = entry.startUs;
	base.flags = entry.flags;
	for (const std::string& flag : fState.runFlags)
		base.AddFlag(flag);

	const SuiteSpec* suite = nullptr;
	if (step.kind == StepKind::kSentinel) {
		base.suite = "sentinel";
		base.suiteVersion = kSentinelVersion;
		base.suiteKit = fState.sentinelKit;
	} else {
		for (const SuiteSpec* candidate : fState.suites) {
			if (candidate->name == step.suite)
				suite = candidate;
		}
		base.suite = step.suite;
		base.suiteVersion = suite != nullptr ? suite->version : 0;
		base.suiteKit = fState.suiteKit[step.suite];
	}

	if (step.kind == StepKind::kSkip) {
		Row row = base;
		row.metric = "skipped";
		row.klass = "info";
		fState.rows.push_back(row);
		return;
	}
	if (step.kind != StepKind::kBench && step.kind != StepKind::kSentinel)
		return;

	std::string text;
	ReadFile(fState.dir + "/raw/" + entry.raw, &text);
	// The engine's own timing is only a measurement if every copy succeeded.
	bool wallOk = entry.exitCode == 0 && entry.signal == 0;
	std::vector<Measurement> measurements = step.parser != "wall" ? Parse(step.parser, text)
		: wallOk ? WallMeasurements(entry.durationUs, entry.userUs, entry.sysUs)
		: std::vector<Measurement>();
	for (const std::string& flag : ParseFlags(step.parser, text))
		base.AddFlag(flag);
	if (measurements.empty()) {
		Row row = base;
		row.metric = "no_data";
		row.klass = "info";
		row.AddFlag("NO_DATA");
		fState.rows.push_back(row);
		return;
	}
	for (const Measurement& measurement : measurements) {
		Row row = base;
		row.metric = measurement.metric;
		row.hasValue = true;
		row.value = measurement.value;
		row.unit = measurement.unit;
		row.better = measurement.better;
		row.klass = suite != nullptr ? suite->ClassOf(measurement.metric) : "info";
		fState.rows.push_back(row);
	}
}


void
RunExecutor::_ClockStart()
{
	// SPEC §6.2: one SNTP query at run start and one at the end, outside timed
	// windows; any failure skips the check silently (CLOCK_UNCHECKED + reason).
	fState.ntpServer = fContext.settings.Get("ntp_server");
	std::string saved;
	if (fState.resumed && ReadFile(fState.dir + "/state/ntp_start", &saved)) {
		std::istringstream fields(saved);
		long long local, server, delay;
		if (fields >> fState.ntpAddress >> local >> server >> delay) {
			fState.ntpStart.localUs = local;
			fState.ntpStart.serverUs = server;
			fState.ntpStart.delayUs = delay;
			fState.haveNtpStart = true;
			fState.clockReason = "";
			return;
		}
	}
	if (fState.resumed && ReadFile(fState.dir + "/state/ntp_skipped", &saved)) {
		fState.clockReason = saved;
		return;
	}
	std::string reason;
	if (fState.ntpServer.empty() || fState.ntpServer == "-")
		reason = "disabled in the settings (ntp_server -)";
	else if (!fPlatform.NetworkUp(&reason))
		reason = "no network: " + reason;
	else if (!fPlatform.ResolveNtpServer(fState.ntpServer, &fState.ntpAddress, &reason)) {
		// reason as given: "dns-timeout: ..." or "cannot resolve ..."
	}
	else if (!fPlatform.QueryNtp(fState.ntpAddress, &fState.ntpStart, &reason))
		reason = "start query to " + fState.ntpAddress + ": " + reason;
	else {
		fState.haveNtpStart = true;
		fState.clockReason = "";
		WriteFile(fState.dir + "/state/ntp_start", fState.ntpAddress + " "
			+ std::to_string(fState.ntpStart.localUs) + " "
			+ std::to_string(fState.ntpStart.serverUs) + " "
			+ std::to_string(fState.ntpStart.delayUs) + "\n");
		return;
	}
	fState.clockReason = reason;
	WriteFile(fState.dir + "/state/ntp_skipped", reason);
}


int
RunExecutor::_PrepareCampaign()
{
	// SPEC §7.1: the campaign is created by its first run; mode, tier and suites
	// are fixed then, and later runs must match.
	std::string runRoot = fContext.settings.Get("run_root");
	fState.campaignPath = CampaignPath(runRoot, fState.campaign);
	std::string mode = fState.overlayDir.empty() ? "image" : "overlay";
	std::string text, error;
	if (ReadFile(fState.campaignPath, &text)) {
		if (!LoadCampaign(fState.campaignPath, fContext.parseSettings, &fState.campaignData,
				&error)) {
			_Error(error);
			return kExitRefused;
		}
		std::string mismatch = CampaignMismatch(fState.campaignData, mode, fState.tier,
			fState.suiteNames);
		if (!mismatch.empty()) {
			_Error(mismatch + " (SPEC §7.1); start a new campaign for this run");
			return kExitRefused;
		}
	} else {
		Campaign& campaign = fState.campaignData;
		campaign.name = fState.campaign;
		campaign.mode = mode;
		campaign.tier = fState.tier;
		campaign.suites = fState.suiteNames;
		std::sort(campaign.suites.begin(), campaign.suites.end());
		std::string order = NormalizeOrder(fRequest.order);
		campaign.order = order.empty() ? "ABBAAB" : order;
		campaign.calibration = fRequest.calibration;
		campaign.expect = fRequest.expect;
		campaign.created = IsoUtc(fState.startRealUs);
	}
	std::string next = fState.campaignData.NextSide();
	if (!next.empty() && next != fState.side)
		_Print("note: campaign %s planned side %s next, this run is side %s\n",
			fState.campaign.c_str(), next.c_str(), fState.side.c_str());
	fState.block = fState.campaignData.RunsOn(fState.side) + 1;
	return kExitOk;
}


void
RunExecutor::_RecordCampaign(const RunData& run)
{
	// SPEC §7.1/§7.4: identity check against the campaign's earlier runs.
	Campaign& campaign = fState.campaignData;
	std::string runsDir = fContext.settings.Get("run_root") + "/runs/";
	std::string status = "ok";
	std::string why;
	auto baseName = [](const std::string& path) { return path.substr(path.rfind('/') + 1); };
	for (const CampaignRun& earlier : campaign.runs) {
		RunData other;
		std::string error;
		if (!LoadRun(runsDir + earlier.id, LoadOptions(), &other, &error))
			continue;
		bool same = other.identity == run.identity;
		if (earlier.side == fState.side && !same && status == "ok") {
			status = "CONFOUNDED";
			why = "identity differs from " + earlier.id + " on the same side";
		} else if (earlier.side != fState.side) {
			if (same && !campaign.calibration && status == "ok") {
				status = "NO_CHANGE";
				why = "identity equals side " + earlier.side + " run " + earlier.id;
			} else if (!same && campaign.calibration && status == "ok") {
				status = "CONFOUNDED";
				why = "calibration campaign, but identity differs from " + earlier.id;
			} else if (!same && !campaign.expect.empty() && status == "ok") {
				for (const auto& entry : run.identity) {
					auto found = other.identity.find(entry.first);
					std::string name = baseName(entry.first);
					if ((found == other.identity.end() || found->second != entry.second)
						&& std::find(campaign.expect.begin(), campaign.expect.end(), name)
							== campaign.expect.end()) {
						status = "CONFOUNDED";
						why = name + " changed, the campaign expects only "
							+ Join(campaign.expect, ",");
						break;
					}
				}
			}
		}
	}
	CampaignRun entry;
	entry.id = run.id;
	entry.side = fState.side;
	entry.block = fState.block;
	entry.identity = status;
	campaign.runs.push_back(entry);
	if (!MakeDirectories(fContext.settings.Get("run_root") + "/campaigns")
		|| !WriteFile(fState.campaignPath, FormatCampaign(campaign)))
		_Error("cannot write " + fState.campaignPath);
	_Print("campaign %s: side %s block %d, identity %s%s%s; %s\n", campaign.name.c_str(),
		fState.side.c_str(), fState.block, status.c_str(), why.empty() ? "" : " - ",
		why.c_str(), NextHint(campaign).c_str());
}


void
RunExecutor::_BootRows()
{
	// SPEC §5.4.5: the first run in a fresh boot consumes the stamp; boot rows
	// (and boot timeline rows from the syslog) come only with a consumed stamp.
	fState.stamp = ConsumeStamp(fContext.settings.Get("run_root"), fState.id,
		fPlatform.BootId(), fPlatform.Now());
	if (fState.stamp.status != "consumed")
		return;
	std::string syslog;
	ReadFile(fPlatform.SyslogPath(), &syslog);
	fState.bootTimeline = ParseBootTimeline(syslog);

	std::vector<std::string> missing;
	Row base;
	base.suite = "boot";
	base.suiteVersion = 1;
	base.suiteKit = SuiteKitId(fState.kitSha256, {"rb_stamp"}, &missing);
	base.rep = 1;
	base.tMonoUs = fState.stamp.systemTimeUs;
	base.flags = fState.runFlags;
	base.bench = "session_stamp";
	base.hasValue = true;
	Row session = base;
	session.metric = "session_stamp_s";
	session.value = fState.stamp.systemTimeUs / 1e6;
	session.unit = "s";
	session.better = "lower";
	session.klass = "verdict";
	fState.rows.push_back(session);
	Row raw = base;
	raw.metric = "stamp_system_time_us";
	raw.value = static_cast<double>(fState.stamp.systemTimeUs);
	raw.unit = "us";
	raw.better = "lower";
	raw.klass = "info";
	fState.rows.push_back(raw);
	for (const auto& milestone : fState.bootTimeline) {
		Row row = base;
		row.bench = "boot_timeline";
		row.metric = milestone.first + "_s";
		row.value = milestone.second / 1e6;
		row.unit = "s";
		row.better = "lower";
		row.klass = BootTimelineClass(milestone.first);
		fState.rows.push_back(row);
	}
	_Print("boot stamp: session started %.3f s after system_time() zero%s\n",
		fState.stamp.systemTimeUs / 1e6, fState.bootTimeline.empty() ? ""
		: (", " + std::to_string(fState.bootTimeline.size()) + " boot timeline milestones").c_str());
}


bool
RunExecutor::_ProbeOverlay(const RunnerOptions& options)
{
	// SPEC §7.2: rb_libprobe with this block's environment maps the overlay
	// library names; the mapped files show whether the overlay applies.
	std::vector<std::string> names = OverlayLibraryNames(fState.overlayDir);
	std::vector<std::string> argv = {fContext.kitDir + "/rb_libprobe"};
	argv.insert(argv.end(), names.begin(), names.end());
	std::string output;
	if (!IsExecutableFile(argv[0])) {
		fState.overlay.problem = "the kit has no rb_libprobe";
		return false;
	}
	RunAndCapture(argv, &output, options.childEnv);
	WriteFile(fState.dir + "/state/libprobe.txt", output);
	fState.overlay = EvaluateProbe(names, ParseProbeOutput(output), fState.overlayDir,
		fState.side, [](const std::string& path) {
			char resolved[PATH_MAX];
			return realpath(path.c_str(), resolved) != nullptr ? std::string(resolved)
				: std::string();
		});
	return fState.overlay.applied;
}


std::string
RunExecutor::_ClockJson() const
{
	std::string json = "{\"status\":" + JsonString(fState.clockStatus)
		+ ",\"reason\":" + (fState.clockReason.empty() ? "null" : JsonString(fState.clockReason))
		+ ",\"server\":" + JsonString(fState.ntpServer)
		+ ",\"address\":" + JsonString(fState.ntpAddress);
	if (fState.clockStatus == "ntp-checked") {
		json += ",\"ratio\":" + JsonNumber(fState.clockRatio)
			+ ",\"skew\":" + (fState.clockSkew ? "true" : "false")
			+ ",\"limit\":" + JsonNumber(kClockSkewLimit)
			+ ",\"local_elapsed_us\":" + std::to_string(fState.ntpEnd.localUs
				- fState.ntpStart.localUs)
			+ ",\"ntp_elapsed_us\":" + std::to_string(fState.ntpEnd.serverUs
				- fState.ntpStart.serverUs)
			+ ",\"delay_start_us\":" + std::to_string(fState.ntpStart.delayUs)
			+ ",\"delay_end_us\":" + std::to_string(fState.ntpEnd.delayUs);
	}
	return json + "}";
}


void
RunExecutor::_ClockEnd()
{
	std::string reason;
	if (fState.haveNtpStart) {
		if (!fPlatform.QueryNtp(fState.ntpAddress, &fState.ntpEnd, &reason)) {
			fState.clockReason = "end query to " + fState.ntpAddress + ": " + reason;
		} else if ((fState.clockRatio = ClockRatio(fState.ntpStart, fState.ntpEnd)) <= 0) {
			fState.clockReason = "end point not after start point";
		} else {
			fState.clockStatus = "ntp-checked";
			fState.clockReason = "";
			fState.clockSkew = std::fabs(fState.clockRatio - 1) > kClockSkewLimit;
		}
	}
	std::string flag = fState.clockStatus != "ntp-checked" ? "CLOCK_UNCHECKED"
		: fState.clockSkew ? "CLOCK_SKEW" : "";
	if (flag.empty())
		return;
	fState.runFlags.push_back(flag);
	for (Row& row : fState.rows)
		row.AddFlag(flag);
}


void
RunExecutor::_Finish(const ThrottleSummary& throttle, Runner& runner, bool interrupted)
{
	int64_t endUs = fPlatform.Now();
	int64_t endRealUs = fPlatform.RealTimeUs();
	std::string done = interrupted
		? "ABORTED interrupted " + IsoUtc(endRealUs) : "OK " + IsoUtc(endRealUs);

	std::string results;
	for (const Row& row : fState.rows)
		results += RowToJson(fState.rowContext, row) + "\n";
	WriteFile(fState.dir + "/results.jsonl", results);
	WriteFile(fState.dir + "/run.json", _RunJson(throttle, done, endUs, endRealUs));
	WriteFile(fState.dir + "/log.txt", _Log(throttle, runner, done, endUs, endRealUs));
	RemoveTree(fState.dir + "/tmp");
	WriteFile(fState.dir + "/DONE", done + "\n");
}


/** @brief run.json "browser": the fingerprint and its parts, or null without the browser suite. */
std::string
RunExecutor::_BrowserJson()
{
	if (fState.browser.empty())
		return "null";
	std::string env;
	for (const std::string& option : fState.jscEnv)
		env += (env.empty() ? "" : ",") + JsonString(option);
	return "{\"fingerprint\":" + JsonString(fState.browser)
		+ ",\"engine\":\"webkitlegacy\",\"jit\":" + JsonString(BrowserJit(Fact(fContext, "arch")))
		+ ",\"jsc_env\":[" + env + "],\"served_from\":\"rb_httpd 127.0.0.1 (loopback)\""
		+ ",\"library\":" + JsonString(Fact(fContext, "cap.webkitlegacy")) + "}";
}


std::string
RunExecutor::_RunJson(const ThrottleSummary& throttle, const std::string& done,
	int64_t endUs, int64_t endRealUs)
{
	const Settings& settings = fContext.settings;
	std::string suites, suiteKits;
	for (const SuiteSpec* suite : fState.suites) {
		suites += (suites.empty() ? "" : ",") + std::string("{\"name\":")
			+ JsonString(suite->name) + ",\"version\":" + std::to_string(suite->version)
			+ ",\"suite_kit\":" + JsonString(fState.suiteKit[suite->name]) + "}";
	}
	std::string series;
	for (double value : throttle.sentinelMbps)
		series += (series.empty() ? "" : ",") + JsonNumber(value);
	std::string flags;
	for (const std::string& flag : fState.runFlags)
		flags += (flags.empty() ? "" : ",") + JsonString(flag);
	std::string quirks;
	for (const std::string& quirk : Words(settings.Get("quirks")))
		quirks += (quirks.empty() ? "" : ",") + JsonString(quirk);
	std::string overlay = "null";
	if (!fState.overlayDir.empty()) {
		std::string libraries;
		for (const OverlayLibrary& library : fState.overlay.libraries) {
			libraries += (libraries.empty() ? "" : ",") + std::string("{\"name\":")
				+ JsonString(library.name) + ",\"path\":" + JsonString(library.path)
				+ ",\"sha256\":" + JsonString(library.sha256) + ",\"from_overlay\":"
				+ (library.fromOverlay ? "true" : "false") + "}";
		}
		overlay = "{\"dir\":" + JsonString(fState.overlayDir) + ",\"applied\":"
			+ (fState.overlay.applied ? "true" : "false") + ",\"problem\":"
			+ (fState.overlay.problem.empty() ? "null" : JsonString(fState.overlay.problem))
			+ ",\"libraries\":[" + libraries + "]}";
	}
	std::string detect;
	for (const auto& item : fContext.facts.Items())
		detect += (detect.empty() ? "" : ",\n    ") + JsonString(item.first) + ":"
			+ JsonString(item.second);

	return "{\n  \"schema\":1,\n  \"run\":" + JsonString(fState.id)
		+ ",\n  \"kind\":\"run\",\n  \"label\":" + JsonString(fState.label)
		+ ",\n  \"tier\":" + JsonString(fState.tier)
		+ ",\n  \"frontend\":\"cli\",\n  \"app_version\":" + JsonString(fContext.appVersion)
		+ ",\n  \"campaign\":" + (fState.campaign.empty() ? "null" : JsonString(fState.campaign))
		+ ",\n  \"side\":" + (fState.side.empty() ? "null" : JsonString(fState.side))
		+ ",\n  \"block\":" + (fState.block == 0 ? "null" : std::to_string(fState.block))
		+ ",\n  \"machine\":" + JsonString(settings.Get("machine_name"))
		+ ",\n  \"arch\":" + JsonString(fState.rowContext.arch)
		+ ",\n  \"env\":" + JsonString(fState.rowContext.env)
		+ ",\n  \"kit_id\":" + JsonString(fState.kitId)
		+ ",\n  \"helpers\":{\"rb_sentinel\":" + JsonString(fState.sentinelKit) + "}"
		+ ",\n  \"suites\":[" + suites + "]"
		+ ",\n  \"flags\":[" + flags + "]"
		+ ",\n  \"clock\":" + _ClockJson()
		+ ",\n  \"boot\":{\"stamp\":" + JsonString(fState.stamp.status)
			+ (fState.stamp.status == "consumed" ? ",\"system_time_us\":"
				+ std::to_string(fState.stamp.systemTimeUs) : std::string())
			+ (fState.stamp.reason.empty() ? std::string() : ",\"reason\":"
				+ JsonString(fState.stamp.reason))
			+ ",\"timeline_milestones\":" + std::to_string(fState.bootTimeline.size()) + "}"
		+ ",\n  \"browser\":" + _BrowserJson()
		+ ",\n  \"mode\":" + (fState.overlayDir.empty() ? "\"image\"" : "\"overlay\"")
		+ ",\n  \"overlay\":" + overlay
		+ ",\n  \"quirks\":[" + quirks + "]"
		+ ",\n  \"sentinel\":{\"mbps\":[" + series + "],\"max_drift\":"
			+ (throttle.maxDrift < 0 ? "null" : JsonNumber(throttle.maxDrift))
			+ ",\"threshold\":" + JsonNumber(atof(settings.Get(
				"limits.sentinel_drift_max").c_str()))
			+ ",\"throttle_suspect\":" + (throttle.throttleSuspect ? "true" : "false") + "}"
		+ ",\n  \"uptime_us_at_start\":" + std::to_string(fState.startUs)
		+ ",\n  \"start\":" + JsonString(IsoUtc(fState.startRealUs))
		+ ",\n  \"end\":" + JsonString(IsoUtc(endRealUs))
		+ ",\n  \"duration_us\":" + std::to_string(endUs - fState.startUs)
		+ ",\n  \"resumed\":" + (fState.resumed ? "true" : "false")
		+ ",\n  \"rows\":" + std::to_string(fState.rows.size())
		+ ",\n  \"done\":" + JsonString(done)
		+ ",\n  \"detect\":{\n    " + detect + "\n  }\n}\n";
}


std::string
RunExecutor::_Log(const ThrottleSummary& throttle, Runner& runner, const std::string& done,
	int64_t endUs, int64_t endRealUs)
{
	const Settings& settings = fContext.settings;
	std::ostringstream log;
	auto fact = [this](const char* key) { return Fact(fContext, key); };

	log << "renkubench run log\n\n== Header\n"
		<< "run            " << fState.id << (fState.resumed ? " (resumed)" : "") << "\n"
		<< "app version    " << fContext.appVersion << "\n"
		<< "kit_id         " << fState.kitId << "\n"
		<< "machine        " << settings.Get("machine_name") << "\n"
		<< "hardware       " << fact("arch") << ", " << fact("cpu.model") << ", "
			<< fact("cpu.count") << " CPUs, " << fact("ram.mib") << " MiB\n"
		<< "env            " << fact("env") << " (detected " << fact("env.detected")
			<< ": " << fact("env.detected_reason") << "; declared "
			<< (fact("env.declared").empty() ? "-" : fact("env.declared")) << ")\n"
		<< "os build       " << fact("os.version") << "\n";
	for (const auto& item : fContext.facts.Items()) {
		if (item.first.compare(0, 9, "identity.") == 0)
			log << "identity       " << item.second << "  " << item.first.substr(9) << "\n";
	}
	if (!fState.browser.empty())
		log << "browser        " << fState.browser << "\n";
	log << "frontend       cli\n"
		<< "tier           " << fState.tier << "\n"
		<< "suites         ";
	for (const SuiteSpec* suite : fState.suites)
		log << suite->name << " v" << suite->version << " (suite_kit "
			<< fState.suiteKit[suite->name] << ") ";
	log << "\nlabel          " << fState.label << "\n"
		<< "campaign       " << (fState.campaign.empty() ? std::string("-")
			: fState.campaign + " side " + fState.side + " block " + std::to_string(fState.block))
			<< "\n"
		<< "settle/warm-up " << (fState.tier == "full" ? "60 s settle, " : "")
			<< (fState.tier == "smoke" ? "no warm-up" : "20 s warm-up") << ", "
			<< Seconds(fContext.settleBetweenUs) << " s between timed steps\n"
		<< "time since boot " << Seconds(fState.startUs) << " s at start\n"
		<< "start          " << IsoUtc(fState.startRealUs) << " (real-time clock, label only)\n";

	log << "\n== Pre-checks\n"
		<< "lock           " << fState.lockPath << " acquired\n"
		<< "foreign teams  none at start\n"
		<< "quirks         " << (settings.Get("quirks").empty() ? "-" : settings.Get("quirks"))
			<< "; screen_blanker guard always on\n";
	for (const LedgerEntry& entry : fState.entries) {
		if (entry.kind == "idle")
			log << "idle           " << entry.suite << ": " << entry.note
				<< (entry.flags.empty() ? "" : " -> block CONTAMINATED") << "\n";
	}
	int skipped = 0;
	for (const Row& row : fState.rows) {
		if (row.metric == "skipped") {
			log << "skipped        " << row.suite << "/" << row.bench << " #" << row.rep
				<< " " << Join(row.flags, " ") << "\n";
			skipped++;
		}
	}
	if (skipped == 0)
		log << "skipped        none\n";
	log << "clock          " << (fState.clockStatus == "ntp-checked"
			? "NTP-checked against " + fState.ntpServer + " (" + fState.ntpAddress + "), ratio "
				+ Number(fState.clockRatio) + (fState.clockSkew ? ": CLOCK_SKEW" : ": ok")
			: "unchecked: " + fState.clockReason) << "\n"
		<< "run flags      " << Join(fState.runFlags, " ") << "\n";
	log << "boot stamp     " << fState.stamp.status
		<< (fState.stamp.status == "consumed" ? ": session started "
			+ Seconds(fState.stamp.systemTimeUs) + " s after system_time() zero" : std::string())
		<< (fState.stamp.reason.empty() ? std::string() : " (" + fState.stamp.reason + ")") << "\n";
	if (!fState.overlayDir.empty()) {
		log << "overlay        " << fState.overlayDir << ", side " << fState.side << ": "
			<< (fState.overlay.applied ? "proof ok" : "OVERLAY_NOT_APPLIED: " + fState.overlay.problem)
			<< "\n";
		for (const OverlayLibrary& library : fState.overlay.libraries)
			log << "  mapped       " << library.name << " <- " << (library.path.empty()
				? std::string("(not mapped)") : library.path) << " " << library.sha256 << "\n";
	}

	log << "\n== Steps\nseq  kind      suite    bench          rep att  dur_s    exit sig "
		"flags / values\n";
	size_t rowIndex = 0;
	for (const LedgerEntry& entry : fState.entries) {
		char line[256];
		snprintf(line, sizeof(line), "%03d  %-9s %-8s %-14s %3d %3d %8s %5d %3d ",
			entry.seq, entry.kind.c_str(), entry.suite.empty() ? "-" : entry.suite.c_str(),
			entry.bench.empty() ? "-" : entry.bench.c_str(), entry.rep, entry.attempt,
			Seconds(entry.durationUs).c_str(), entry.exitCode, entry.signal);
		log << line << (entry.flags.empty() ? "" : Join(entry.flags, ",") + " ");
		std::string values;
		while (rowIndex < fState.rows.size()
			&& fState.rows[rowIndex].tMonoUs == entry.startUs
			&& fState.rows[rowIndex].bench == entry.bench
			&& fState.rows[rowIndex].rep == entry.rep) {
			const Row& row = fState.rows[rowIndex++];
			if (row.hasValue)
				values += row.metric + "=" + Number(row.value) + " ";
		}
		log << (values.empty() ? entry.note : values) << "\n";
	}

	log << "\n== Sentinel (rb_sentinel, MB/s)\nseries         ";
	for (double value : throttle.sentinelMbps)
		log << Number(value) << " ";
	log << "\nmax drift      "
		<< (throttle.maxDrift < 0 ? std::string("-") : Number(throttle.maxDrift * 100) + " %")
		<< " (threshold " << Number(atof(settings.Get("limits.sentinel_drift_max").c_str())
			* 100) << " %)\n"
		<< "throttle       " << (throttle.throttleSuspect
			? "SUSPECT: rows next to a drifted sentinel are flagged THROTTLE_SUSPECT"
			: "no") << "\n";

	log << "\n== Summary per suite\n";
	for (const SuiteSpec* suite : fState.suites) {
		log << suite->name << "\n";
		std::vector<std::pair<std::string, std::string>> keys;
		for (const Row& row : fState.rows) {
			auto key = std::make_pair(row.bench, row.metric);
			if (row.suite == suite->name && row.hasValue
				&& std::find(keys.begin(), keys.end(), key) == keys.end())
				keys.push_back(key);
		}
		char header[160];
		snprintf(header, sizeof(header), "  %-14s %-18s %3s %12s %12s %12s %8s %-8s %s\n",
			"bench", "metric", "n", "median", "min", "max", "spread", "class", "unit");
		log << header;
		for (const auto& key : keys) {
			std::vector<double> values;
			std::string unit, klass;
			int flagged = 0;
			for (const Row& row : fState.rows) {
				if (row.suite == suite->name && row.bench == key.first
					&& row.metric == key.second && row.hasValue) {
					values.push_back(row.value);
					unit = row.unit;
					klass = row.klass;
					bool bad = row.HasFlag("CONTAMINATED") || row.HasFlag("CRASH")
						|| row.HasFlag("TIMEOUT") || row.HasFlag("THROTTLE_SUSPECT");
					flagged += bad ? 1 : 0;
				}
			}
			Summary summary = Summarize(values);
			char line[200];
			snprintf(line, sizeof(line), "  %-14s %-18s %3d %12s %12s %12s %7.1f%% %-8s %s%s\n",
				key.first.c_str(), key.second.c_str(), summary.n,
				Number(summary.median).c_str(), Number(summary.min).c_str(),
				Number(summary.max).c_str(), summary.spread * 100, klass.c_str(),
				unit.c_str(), flagged > 0 ? (" (" + std::to_string(flagged)
					+ " flagged)").c_str() : "");
			log << line;
		}
	}

	log << "\n== Footer\n"
		<< "end            " << IsoUtc(endRealUs) << "\n"
		<< "duration       " << Seconds(endUs - fState.startUs) << " s\n";
	std::string crashes;
	ReadFile(fState.dir + "/crashes.txt", &crashes);
	log << "crashes        " << (crashes.empty() ? "none\n" : "\n" + crashes);
	std::vector<std::string> kills = runner.BlankerKills();
	log << "blanker kills  " << kills.size() << "\n";
	for (const std::string& kill : kills)
		log << "  " << kill << "\n";
	log << "ntp            " << (fState.clockStatus == "ntp-checked"
			? "start delay " + std::to_string(fState.ntpStart.delayUs) + " us, end delay "
				+ std::to_string(fState.ntpEnd.delayUs) + " us, ratio " + Number(fState.clockRatio)
			: "not checked (" + fState.clockReason + ")") << "\n"
		<< "rows           " << fState.rows.size() << "\n"
		<< "DONE           " << done << "\n";
	return log.str();
}

}	// namespace


std::string
CompactUtc(int64_t realTimeUs)
{
	time_t seconds = static_cast<time_t>(realTimeUs / 1000000);
	struct tm parts;
	gmtime_r(&seconds, &parts);
	char buffer[32];
	strftime(buffer, sizeof(buffer), "%Y%m%dT%H%M%SZ", &parts);
	return buffer;
}


std::string
SafeName(const std::string& text)
{
	std::string safe = text;
	for (char& c : safe) {
		if (!isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_' && c != '-')
			c = '_';
	}
	return safe.empty() ? std::string("run") : safe;
}


int
ExecuteOverlayCampaign(const RunRequest& request, RunContext& context)
{
	std::string order = request.order.empty() ? "ABBAAB" : NormalizeOrder(request.order);
	if (order.empty()) {
		fprintf(context.err, "renkubench: block order may contain only A and B\n");
		return kExitUsage;
	}
	// An existing campaign continues with the rest of its own order.
	Campaign existing;
	std::string error;
	std::string path = CampaignPath(context.settings.Get("run_root"), SafeName(request.campaign));
	std::string text;
	if (ReadFile(path, &text)) {
		if (!LoadCampaign(path, context.parseSettings, &existing, &error)) {
			fprintf(context.err, "renkubench: %s\n", error.c_str());
			return kExitRefused;
		}
		int next = existing.NextIndex();
		if (next < 0) {
			fprintf(context.err, "renkubench: campaign %s is complete\n", existing.name.c_str());
			return kExitRefused;
		}
		order = existing.order.substr(static_cast<size_t>(next));
	}
	for (size_t i = 0; i < order.size(); i++) {
		if (Runner::StopRequested())
			return kExitInterrupted;
		RunRequest block = request;
		block.side = std::string(1, order[i]);
		fprintf(context.out, "overlay campaign %s: block %zu of %zu, side %s\n",
			request.campaign.c_str(), i + 1, order.size(), block.side.c_str());
		fflush(context.out);
		int result = ExecuteRun(block, context);
		if (result != kExitOk)
			return result;
	}
	return kExitOk;
}


int
ExecuteRun(const RunRequest& request, RunContext& context)
{
	RunExecutor executor(request, context);
	return executor.Execute();
}

}	// namespace rb
