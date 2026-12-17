/**
 * @file test_stage2.cpp
 * @brief Tests for plan building, parsers, rows, ledger, throttle flags, kit ids,
 *        the lock, and whole runs against a fake kit of shell scripts.
 *
 * Portable (POSIX): runs on the build host and on Haiku. The whole-run tests
 * use a FakePlatform (scripted teams and CPU load, near-zero sleeps).
 */
#include "FileUtil.h"
#include "KitInfo.h"
#include "Lock.h"
#include "Compare.h"
#include "History.h"
#include "Commands.h"
#include "Campaign.h"
#include "Boot.h"
#include "Browser.h"
#include "Manifest.h"
#include "Ntp.h"
#include "Parsers.h"
#include "Plan.h"
#include "Platform.h"
#include "Results.h"
#include "Run.h"
#include "RunData.h"
#include "Runner.h"
#include "Settings.h"

#include "TestCheck.h"

#include <algorithm>
#include <climits>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <sys/stat.h>
#include <memory>
#include <thread>
#include <unistd.h>

namespace rb {
bool MiniParseDriverSettings(const std::string& text, SettingsNode* root);
}

namespace {

bool
Near(double a, double b)
{
	return std::fabs(a - b) < 1e-9 * std::max(1.0, std::fabs(b));
}


const rb::Measurement*
FindMetric(const std::vector<rb::Measurement>& rows, const std::string& metric)
{
	for (const rb::Measurement& row : rows) {
		if (row.metric == metric)
			return &row;
	}
	return nullptr;
}


std::string
Fixture(const std::string& directory, const std::string& name)
{
	std::string text;
	bool ok = rb::ReadFile(directory + "/" + name, &text);
	CHECK(ok);
	if (!ok)
		fprintf(stderr, "  fixture %s/%s missing\n", directory.c_str(), name.c_str());
	return text;
}


std::string
TempDir()
{
	char path[] = "/tmp/rb_stage2_XXXXXX";
	char* made = mkdtemp(path);
	return made != nullptr ? made : "";
}


// ---- parsers ----

void
TestParsers(const std::string& fixtures)
{
	std::vector<rb::Measurement> rows = rb::Parse("syscall_time",
		Fixture(fixtures, "syscall_time.txt"));
	CHECK(rows.size() == 1 && rows[0].metric == "us_per_syscall"
		&& Near(rows[0].value, 0.60754) && rows[0].unit == "us" && rows[0].better == "lower");

	rows = rb::Parse("syscallbench", Fixture(fixtures, "syscallbenchTest.txt"));
	CHECK(rows.size() == 3);
	CHECK(FindMetric(rows, "syscall_ns") && FindMetric(rows, "syscall_ns")->value == 622);
	CHECK(FindMetric(rows, "libcall_ns") && FindMetric(rows, "libcall_ns")->value == 6);
	CHECK(FindMetric(rows, "overhead_ns") && FindMetric(rows, "overhead_ns")->value == 0);
	rows = rb::Parse("syscallbench", "overhead time: -3 nanoseconds\n");
	CHECK(rows.size() == 1 && rows[0].value == -3);

	rows = rb::Parse("ctxbench", Fixture(fixtures, "ctxbenchTest.txt"));
	CHECK(rows.size() == 3);
	CHECK(FindMetric(rows, "min_latency_us") && Near(FindMetric(rows, "min_latency_us")->value, 3.08));
	CHECK(FindMetric(rows, "mean_latency_us")
		&& Near(FindMetric(rows, "mean_latency_us")->value, 3.191995));
	CHECK(FindMetric(rows, "max_latency_us") && Near(FindMetric(rows, "max_latency_us")->value, 7.56));

	rows = rb::Parse("fork", Fixture(fixtures, "forkbenchTest_200_0.txt"));
	CHECK(rows.size() == 1 && rows[0].metric == "us_per_fork" && rows[0].value == 783);
	rows = rb::Parse("fork", Fixture(fixtures, "forkbenchTest_50_16777216.txt"));
	CHECK(rows.size() == 1 && rows[0].value == 1315);
	rows = rb::Parse("exec", Fixture(fixtures, "execbenchTest_200.txt"));
	CHECK(rows.size() == 1 && rows[0].metric == "us_per_exec" && rows[0].value == 2531);

	rows = rb::Parse("sentinel", "noise\nsentinel mbps=1234.50 bytes=1 seconds=3.000 threads=1\n");
	CHECK(rows.size() == 1 && rows[0].metric == "sha256_16k_mbps" && Near(rows[0].value, 1234.5)
		&& rows[0].better == "higher");

	CHECK(rb::Parse("fork", "garbage\n").empty());
	CHECK(rb::Parse("syscall_time", " usecs/syscall").empty());
	CHECK(rb::Parse("nosuchparser", "Time: 5 microseconds.").empty());
	CHECK(rb::HasParser("exec") && !rb::HasParser("nosuchparser"));
}


// ---- manifests and plans ----

rb::SettingsNode
Node(const std::string& name, std::vector<std::string> values,
	std::vector<rb::SettingsNode> children = {})
{
	rb::SettingsNode node;
	node.name = name;
	node.values = values;
	node.children = children;
	return node;
}


rb::SettingsNode
TierNode(const std::string& tier, int reps, const std::string& command)
{
	return Node(tier, {}, {Node("reps", {std::to_string(reps)}), Node("command", {command})});
}


/** @brief A small kernel-like manifest tree. */
rb::SettingsNode
KernelTree()
{
	rb::SettingsNode root;
	root.children = {
		Node("name", {"kernel"}),
		Node("version", {"1"}),
		Node("kit_items", {"syscall_time", "forkbenchTest"}),
		Node("metric_class", {}, {Node("max_latency_us", {"info"})}),
		Node("bench", {"syscall_time"}, {Node("parser", {"syscall_time"}),
			Node("timeout_s", {"60"}), TierNode("quick", 2, "{kit}/syscall_time"),
			TierNode("smoke", 1, "{kit}/syscall_time")}),
		Node("bench", {"fork_0"}, {Node("parser", {"fork"}),
			TierNode("quick", 3, "{kit}/forkbenchTest 200 0"),
			TierNode("full", 3, "{kit}/forkbenchTest 500 0")}),
	};
	return root;
}


void
TestManifest()
{
	rb::SuiteSpec suite;
	std::string error;
	CHECK(rb::SuiteFromTree(KernelTree(), &suite, &error));
	CHECK(suite.name == "kernel" && suite.version == 1 && suite.benches.size() == 2);
	CHECK(suite.kitItems.size() == 2);
	CHECK(suite.ClassOf("max_latency_us") == "info" && suite.ClassOf("us_per_fork") == "verdict");
	CHECK(suite.benches[0].timeoutS == 60 && suite.benches[1].timeoutS == 300);
	CHECK(suite.benches[1].tiers.at("quick").reps == 3
		&& suite.benches[1].tiers.at("full").command == "{kit}/forkbenchTest 500 0");

	rb::SettingsNode bad = KernelTree();
	bad.children[0].values = {};
	CHECK(!rb::SuiteFromTree(bad, &suite, &error) && error.find("name") != std::string::npos);
	bad = KernelTree();
	bad.children[4].children[2] = TierNode("quick", 0, "{kit}/x");
	CHECK(!rb::SuiteFromTree(bad, &suite, &error) && error.find("reps") != std::string::npos);
	bad = KernelTree();
	bad.children[3].children[0].values = {"maybe"};
	CHECK(!rb::SuiteFromTree(bad, &suite, &error));
}


std::string
Kinds(const std::vector<rb::Step>& steps)
{
	std::string text;
	for (const rb::Step& step : steps) {
		text += text.empty() ? "" : " ";
		text += step.kind == rb::StepKind::kBench || step.kind == rb::StepKind::kSkip
			? step.bench + "#" + std::to_string(step.rep) : rb::StepKindName(step.kind);
	}
	return text;
}


void
TestPlan()
{
	rb::SuiteSpec suite;
	std::string error;
	rb::SuiteFromTree(KernelTree(), &suite, &error);
	rb::PlanOptions options;
	options.kitDir = "/k";
	options.tmpDir = "/t";
	options.cpuCount = 4;
	options.tier = "quick";
	std::vector<rb::Step> steps;
	CHECK(rb::BuildPlan({suite}, options, &steps, &error));
	// Round-robin: rep 1 of every bench, then rep 2, ...; sentinels around the suite.
	CHECK(Kinds(steps) == "warmup sentinel idle syscall_time#1 fork_0#1 syscall_time#2 "
		"fork_0#2 fork_0#3 sentinel");
	CHECK(steps.front().seq == 1 && steps.back().seq == static_cast<int>(steps.size()));
	CHECK(steps[0].argv.size() == 5 && steps[0].argv[0] == "/k/rb_sentinel"
		&& steps[0].argv[2] == "4");
	CHECK(steps[1].argv.size() == 3 && steps[1].argv[2] == "3" && steps[1].rep == 1);
	CHECK(steps.back().rep == 2 && steps.back().bench == "sentinel");
	CHECK(steps[4].argv.size() == 3 && steps[4].argv[0] == "/k/forkbenchTest"
		&& steps[4].argv[1] == "200" && steps[4].timeoutS == 300);

	options.tier = "full";
	CHECK(rb::BuildPlan({suite}, options, &steps, &error));
	CHECK(Kinds(steps) == "settle warmup sentinel idle fork_0#1 fork_0#2 fork_0#3 sentinel");
	CHECK(steps[0].settleUs == 60000000);

	options.tier = "smoke";
	CHECK(rb::BuildPlan({suite}, options, &steps, &error));
	CHECK(Kinds(steps) == "sentinel idle syscall_time#1 sentinel");

	options.tier = "quick";
	options.isExecutable = [](const std::string& path) { return path != "/k/forkbenchTest"; };
	CHECK(rb::BuildPlan({suite}, options, &steps, &error));
	CHECK(steps[4].kind == rb::StepKind::kSkip && steps[4].reason == "kit:missing");

	options.tier = "huge";
	CHECK(!rb::BuildPlan({suite}, options, &steps, &error) && error.find("tier") != std::string::npos);
	rb::SuiteSpec fullOnly = suite;
	fullOnly.benches.erase(fullOnly.benches.begin());
	options.tier = "smoke";
	CHECK(!rb::BuildPlan({fullOnly}, options, &steps, &error));

	std::vector<std::string> argv = rb::ExpandCommand("{kit}/x  -o {tmp}/y ", "/k", "/t");
	CHECK(argv.size() == 3 && argv[0] == "/k/x" && argv[2] == "/t/y");
}


// ---- rows, ledger, throttle, summaries ----

void
TestResults()
{
	rb::RowContext context;
	context.run = "R1";
	context.machine = "m";
	context.arch = "arm64";
	context.env = "bare-metal";
	context.kit = "abc";
	context.tier = "quick";
	rb::Row row;
	row.suite = "kernel";
	row.suiteVersion = 1;
	row.suiteKit = "def";
	row.bench = "fork_0";
	row.metric = "us_per_fork";
	row.hasValue = true;
	row.value = 783;
	row.unit = "us";
	row.better = "lower";
	row.klass = "verdict";
	row.rep = 2;
	row.attempt = 1;
	row.flags = {"CLOCK_UNCHECKED"};
	row.tMonoUs = 81234567;
	CHECK(rb::RowToJson(context, row) == "{\"schema\":2,\"run\":\"R1\",\"campaign\":null,"
		"\"machine\":\"m\",\"arch\":\"arm64\",\"env\":\"bare-metal\",\"kit\":\"abc\","
		"\"suite_kit\":\"def\",\"frontend\":\"cli\",\"suite\":\"kernel\",\"suite_version\":1,"
		"\"tier\":\"quick\",\"bench\":\"fork_0\",\"metric\":\"us_per_fork\",\"value\":783,"
		"\"unit\":\"us\",\"better\":\"lower\",\"class\":\"verdict\",\"side\":null,"
		"\"block\":null,\"rep\":2,\"attempt\":1,\"flags\":[\"CLOCK_UNCHECKED\"],"
		"\"t_mono_us\":81234567}");
	row.hasValue = false;
	CHECK(rb::RowToJson(context, row).find("\"value\":null") != std::string::npos);

	CHECK(rb::JsonString("a\"b\\c\n\x01") == "\"a\\\"b\\\\c\\n\\u0001\"");
	CHECK(rb::JsonNumber(0.60754) == "0.60754" && rb::JsonNumber(3.191995) == "3.191995");
	CHECK(rb::JsonNumber(NAN) == "null");
	CHECK(strtod(rb::JsonNumber(1.0 / 3).c_str(), nullptr) == 1.0 / 3);

	rb::LedgerEntry entry;
	entry.seq = 7;
	entry.kind = "bench";
	entry.suite = "kernel";
	entry.bench = "fork_0";
	entry.rep = 2;
	entry.attempt = 3;
	entry.final = false;
	entry.raw = "007-fork_0-2.3.txt";
	entry.durationUs = 123456;
	entry.exitCode = -1;
	entry.signal = 11;
	entry.flags = {"CRASH", "CONTAMINATED"};
	entry.startUs = 99;
	entry.note = "tab\there";
	std::string line = rb::FormatLedgerLine(entry);
	rb::LedgerEntry parsed;
	CHECK(rb::ParseLedgerLine(line, &parsed));
	CHECK(parsed.seq == 7 && parsed.kind == "bench" && parsed.bench == "fork_0"
		&& parsed.rep == 2 && parsed.attempt == 3 && !parsed.final
		&& parsed.raw == entry.raw && parsed.durationUs == 123456 && parsed.exitCode == -1
		&& parsed.signal == 11 && parsed.flags == entry.flags && parsed.startUs == 99
		&& parsed.note == "tab here");
	rb::LedgerEntry empty;
	CHECK(rb::ParseLedgerLine(rb::FormatLedgerLine(empty), &parsed) && parsed.flags.empty()
		&& parsed.suite.empty());
	CHECK(!rb::ParseLedgerLine("1\tbench\n", &parsed));
	CHECK(!rb::ParseLedgerLine("x\tbench\t-\t-\t1\t1\t1\t-\t0\t0\t0\t-\t0\t-\n", &parsed));

	rb::Summary summary = rb::Summarize({3, 1, 2, 10});
	CHECK(summary.n == 4 && summary.median == 2.5 && summary.min == 1 && summary.max == 10
		&& Near(summary.spread, 9 / 2.5));
	CHECK(rb::Summarize({}).n == 0);
}


rb::Row
SimpleRow(const std::string& bench, double value)
{
	rb::Row row;
	row.bench = bench;
	row.metric = "m";
	row.hasValue = true;
	row.value = value;
	return row;
}


void
TestThrottle()
{
	// Port of the Pi harness's ThrottleTests.test_segments.
	std::vector<rb::Row> rows = {SimpleRow("sentinel", 100), SimpleRow("a", 1),
		SimpleRow("sentinel", 99.5), SimpleRow("b", 1), SimpleRow("sentinel", 96),
		SimpleRow("c", 1), SimpleRow("sentinel", 95)};
	rows.insert(rows.begin(), SimpleRow("before", 1));
	rb::ThrottleSummary summary = rb::FlagThrottle(&rows, 0.02);
	CHECK(!rows[0].HasFlag("THROTTLE_SUSPECT"));		// before the first sentinel
	CHECK(!rows[2].HasFlag("THROTTLE_SUSPECT"));		// a: 0 % / 0.5 %
	CHECK(rows[4].HasFlag("THROTTLE_SUSPECT"));		// b: 0.5 % / 4 %
	CHECK(rows[6].HasFlag("THROTTLE_SUSPECT"));		// c: 4 % / 5 %
	CHECK(summary.throttleSuspect && Near(summary.maxDrift, 0.05));
	CHECK(summary.sentinelMbps.size() == 4);
	for (const rb::Row& row : rows) {
		if (row.bench == "sentinel")
			CHECK(!row.HasFlag("THROTTLE_SUSPECT"));
	}

	std::vector<rb::Row> none = {SimpleRow("a", 1)};
	summary = rb::FlagThrottle(&none, 0.02);
	CHECK(none[0].flags.empty() && !summary.throttleSuspect && summary.maxDrift < 0);

	// A sentinel without a value (NO_DATA) does not count.
	std::vector<rb::Row> noData = {SimpleRow("sentinel", 100), SimpleRow("a", 1),
		SimpleRow("sentinel", 50)};
	noData[2].hasValue = false;
	summary = rb::FlagThrottle(&noData, 0.02);
	CHECK(noData[1].flags.empty() && summary.sentinelMbps.size() == 1);
}


void
TestKitIds()
{
	// Expected values computed with kits/build/kit-ids.sh's definition (shasum -a 256).
	std::string sums = "aaa  x\nbbb  y\nccc  z\n";
	std::vector<std::string> missing;
	CHECK(rb::KitId(sums) == "e4e611539e43");
	CHECK(rb::SuiteKitId(sums, {"z", "x"}, &missing) == "68052ac935a7" && missing.empty());
	CHECK(rb::SuiteKitId(sums, {"x", "q"}, &missing).empty() && missing.size() == 1
		&& missing[0] == "q");
	CHECK(rb::KitItemHash(sums, "y") == "bbb" && rb::KitItemHash(sums, "q").empty());
}


void
TestLock()
{
	std::string dir = TempDir();
	std::string lock = dir + "/bench.lock";
	std::string holder;
	CHECK(rb::AcquireLock(lock, "owner A", &holder) == rb::LockResult::kAcquired);
	CHECK(rb::AcquireLock(lock, "owner B", &holder) == rb::LockResult::kBusy
		&& holder == "owner A");
	CHECK(!rb::ReleaseLock(lock, "owner B"));
	struct stat info;
	CHECK(stat(lock.c_str(), &info) == 0);
	CHECK(rb::ReleaseLock(lock, "owner A"));
	CHECK(stat(lock.c_str(), &info) != 0);
	CHECK(rb::AcquireLock(dir + "/missing/x.lock", "o", &holder) == rb::LockResult::kError);
	// A lock made by a shell harness (mkdir only, no owner file) is busy too.
	mkdir(lock.c_str(), 0755);
	CHECK(rb::AcquireLock(lock, "o", &holder) == rb::LockResult::kBusy && holder.empty());
	rb::RemoveTree(dir);
}


// ---- whole runs against a fake kit ----

/** @brief Scripted platform: teams from marker files, CPU load, short sleeps. */
class FakePlatform : public rb::Platform {
public:
	std::string foreignMarker;		///< if this file exists, one foreign team is listed
	bool consumeMarker = true;		///< remove the marker after reporting it once
	double busyFraction = 0;		///< CPU load the idle check sees
	int64_t base = rb::Platform::Now();

	void Sleep(int64_t us) override
	{
		rb::Platform::Sleep(std::min<int64_t>(us, 2000));
	}

	std::vector<rb::TeamEntry> Teams() override
	{
		struct stat info;
		if (!foreignMarker.empty() && stat(foreignMarker.c_str(), &info) == 0) {
			if (consumeMarker)
				unlink(foreignMarker.c_str());
			return {{424242, "/boot/system/bin/jam -q -j8"}};
		}
		return {};
	}

	bool CpuActiveTimes(std::vector<int64_t>* active) override
	{
		int64_t busy = static_cast<int64_t>((Now() - base) * busyFraction);
		*active = {busy, busy};
		return true;
	}

	std::string SyslogPath() override { return syslog; }
	std::string syslog = "/nonexistent/syslog";

	// Browser steps: committed memory of the sampled child (SPEC §2.3).
	int64_t memoryBytes = -1;
	int memoryReads = 0;
	int64_t TeamMemoryBytes(int32_t) override
	{
		memoryReads++;
		return memoryBytes;
	}

	// No real network in the tests: a scripted NTP server whose clock runs
	// clockFactor times as fast as Now() (SPEC §6.2 tests).
	bool network = false;
	bool ntpAnswers = true;
	double clockFactor = 1.0;
	int ntpQueries = 0;

	bool NetworkUp(std::string* reason) override
	{
		if (!network)
			*reason = "test platform without network";
		return network;
	}

	bool dnsHangs = false;

	bool ResolveNtpServer(const std::string&, std::string* address, std::string* reason) override
	{
		if (dnsHangs) {
			return rb::ResolveWithTimeout([](std::string*, std::string*) {
				usleep(1000000);
				return false;
			}, 50000, address, reason);
		}
		*address = "192.0.2.123";
		return true;
	}

	bool QueryNtp(const std::string&, rb::NtpPoint* point, std::string* reason) override
	{
		ntpQueries++;
		if (!ntpAnswers) {
			*reason = "no answer within 2 s";
			return false;
		}
		int64_t now = Now();
		point->localUs = now;
		point->serverUs = 3900000000000000LL + static_cast<int64_t>((now - base) * clockFactor);
		point->delayUs = 150;
		return true;
	}
};


void
WriteScript(const std::string& path, const std::string& body)
{
	rb::WriteFile(path, "#!/bin/sh\n" + body);
	chmod(path.c_str(), 0755);
}


/** @brief A fake kit: kernel-like benches printing fixture-style output, and rb_sentinel. */
struct FakeKit {
	std::string root;
	std::string kit;
	std::vector<rb::SuiteSpec> suites;

	explicit FakeKit(const std::string& closingSentinel = "100.4")
	{
		root = TempDir();
		kit = root + "/kit";
		rb::MakeDirectories(kit);
		WriteScript(kit + "/rb_sentinel",
			"if [ \"$1\" = --threads ]; then echo warmup; exit 0; fi\n"
			"n=$(cat \"$0.count\" 2>/dev/null || echo 0); n=$((n+1)); echo $n > \"$0.count\"\n"
			"if [ $n = 1 ]; then v=100; else v=" + closingSentinel + "; fi\n"
			"echo \"sentinel mbps=$v bytes=1 seconds=3 threads=1\"\n");
		WriteScript(kit + "/syscall_time", "echo '0.607540 usecs/syscall'\n");
		WriteScript(kit + "/forkbenchTest", "echo \"Time: $(( $1 + 583 )) microseconds.\"\n");
		WriteScript(kit + "/sleeper", "exec sleep 30\n");
		WriteScript(kit + "/crasher", "kill -SEGV $$\n");
		WriteScript(kit + "/dirty",
			"if [ ! -f \"$0.done\" ] || [ -n \"$ALWAYS\" ]; then touch \"$0.done\"; touch \"$1\"; fi\n"
			"echo 'Time: 5 microseconds.'\n");
		WriteScript(kit + "/slow", "touch \"$1\"; sleep 2; echo 'Time: 7 microseconds.'\n");
		// Stage 4: three runs of an alpha-like row (min 10), a 1 s nap, a failing copy.
		WriteScript(kit + "/counter",
			"n=$(cat \"$0.count\" 2>/dev/null || echo 0); n=$((n+1)); echo $n > \"$0.count\"\n"
			"case $n in 1) v=30;; 2) v=10;; *) v=20;; esac\n"
			"echo \"overlay   Row A   $v.0 us/op\"\n");
		WriteScript(kit + "/nap", "sleep 1; echo \"copy $1\"\n");
		WriteScript(kit + "/failsome", "[ \"$1\" = 2 ] && exit 1; exit 0\n");
		// Overlay proof stand-in: maps a name from the first LIBRARY_PATH directory if the
		// file is there (as the runtime loader would), else from syslib/.
		rb::MakeDirectories(root + "/syslib");
		// Names no program loads: on Haiku LIBRARY_PATH also applies to /bin/sh running
		// the fake probe, and a fake libroot.so there would stop it from starting.
		rb::WriteFile(root + "/syslib/librbtesta.so", "liba-v1");
		rb::WriteFile(root + "/syslib/librbtestb.so", "libb-v1");
		WriteScript(kit + "/rb_libprobe",
			"for n in \"$@\"; do echo \"load $n ok\"; done\n"
			"d=${LIBRARY_PATH%%:*}\n"
			"for n in \"$@\"; do\n"
			"  if [ -z \"$IGNORE_LP\" ] && [ -n \"$d\" ] && [ -f \"$d/$n\" ]; then echo \"image $d/$n\";\n"
			"  else echo \"image " + root + "/syslib/$n\"; fi\n"
			"done\n"
			"echo \"image /boot/system/runtime_loader\"\n");
		rb::WriteFile(kit + "/kit.sha256",
			"1111  forkbenchTest\n2222  rb_sentinel\n3333  syscall_time\n");

		rb::SuiteSpec suite;
		std::string error;
		rb::SuiteFromTree(KernelTree(), &suite, &error);
		suites.push_back(suite);
	}

	~FakeKit() { rb::RemoveTree(root); }

	/** @brief A suite "extra" with one bench running @p command (parser fork). */
	void AddSuite(const std::string& command, int timeoutS = 60, int reps = 1)
	{
		rb::SuiteSpec suite;
		suite.name = "extra";
		suite.version = 3;
		rb::BenchSpec bench;
		bench.id = "x";
		bench.parser = "fork";
		bench.timeoutS = timeoutS;
		bench.tiers["quick"] = {reps, command};
		suite.benches.push_back(bench);
		suites.push_back(suite);
	}
};


struct RunFixture {
	FakeKit& kit;
	FakePlatform platform;
	rb::RunContext context;
	std::string runs;
	std::string outPath;

	explicit RunFixture(FakeKit& fakeKit)
		:
		kit(fakeKit)
	{
		rb::SettingsMap map = {{"machine_name", "test box"},
			{"run_root", kit.root + "/root"}, {"lock", kit.root + "/bench.lock"}};
		context.settings = rb::Settings::FromMap(map);
		context.platform = &platform;
		context.kitDir = kit.kit;
		context.suites = kit.suites;
		context.appVersion = "test";
		context.facts.Add("arch", "x86_64");
		context.facts.Add("cpu.count", "2");
		context.facts.Add("env", "bare-metal");
		context.facts.Add("env.flags", "");
		context.runnerTuning.monitorTickUs = 20000;
		context.runnerTuning.foreignWaitUs = 0;
		context.runnerTuning.idleRetryUs = 0;
		context.runnerTuning.idleSampleUs = 3000;
		context.settleBetweenUs = 0;
		context.planTuning.warmupS = 1;
		context.parseSettings = rb::MiniParseDriverSettings;	// libroot's parser on Haiku
		runs = kit.root + "/root/runs";
		outPath = kit.root + "/out.txt";
	}

	int Run(const rb::RunRequest& request)
	{
		context.suites = kit.suites;
		FILE* out = fopen(outPath.c_str(), "w");
		context.out = out;
		context.err = out;
		int result = rb::ExecuteRun(request, context);
		fclose(out);
		return result;
	}

	std::string Output()
	{
		std::string text;
		rb::ReadFile(outPath, &text);
		return text;
	}

	/** @brief The only run directory. */
	std::string RunDir()
	{
		std::vector<std::string> names = rb::ListNames(runs);
		return names.size() == 1 ? runs + "/" + names[0] : "";
	}

	std::vector<std::string> Lines(const std::string& name)
	{
		std::string text;
		rb::ReadFile(RunDir() + "/" + name, &text);
		std::vector<std::string> lines;
		std::istringstream stream(text);
		std::string line;
		while (std::getline(stream, line))
			lines.push_back(line);
		return lines;
	}
};


rb::RunRequest
Request(std::vector<std::string> suites = {"kernel"})
{
	rb::RunRequest request;
	request.suites = suites;
	request.tier = "quick";
	request.label = "t1";
	return request;
}


size_t
Count(const std::vector<std::string>& lines, const std::string& needle)
{
	return std::count_if(lines.begin(), lines.end(),
		[&](const std::string& line) { return line.find(needle) != std::string::npos; });
}


void
TestRunComplete()
{
	FakeKit kit("90");	// closing sentinel 10 % below the first: THROTTLE_SUSPECT
	RunFixture fixture(kit);
	CHECK(fixture.Run(Request()) == rb::kExitOk);
	std::string dir = fixture.RunDir();
	CHECK(!dir.empty());
	CHECK(dir.find("-0001-test_box-t1") != std::string::npos);
	std::string done;
	CHECK(rb::ReadFile(dir + "/DONE", &done) && done.compare(0, 3, "OK ") == 0);

	std::vector<std::string> rows = fixture.Lines("results.jsonl");
	// 2 sentinels + syscall_time x2 + fork_0 x3.
	CHECK(rows.size() == 7);
	CHECK(Count(rows, "\"metric\":\"sha256_16k_mbps\"") == 2);
	CHECK(Count(rows, "\"bench\":\"fork_0\"") == 3);
	CHECK(Count(rows, "\"metric\":\"us_per_fork\",\"value\":783") == 3);
	CHECK(Count(rows, "\"suite_kit\":\"") == 7);
	CHECK(Count(rows, "\"suite\":\"sentinel\",\"suite_version\":1") == 2);
	CHECK(Count(rows, "THROTTLE_SUSPECT") == 5);
	CHECK(Count(rows, "CLOCK_UNCHECKED") == 7);
	CHECK(Count(rows, "\"machine\":\"test box\"") == 7);
	CHECK(Count(rows, "\"kit\":\"" + rb::KitId("1111  forkbenchTest\n2222  rb_sentinel\n"
		"3333  syscall_time\n") + "\"") == 7);

	std::vector<std::string> ledger = fixture.Lines("ledger.tsv");
	CHECK(ledger.size() == 9);	// warmup, sentinel, idle, 5 benches, closing sentinel
	CHECK(Count(ledger, "\tidle\t") == 1);
	std::vector<std::string> raw = rb::ListNames(dir + "/raw");
	CHECK(std::find(raw.begin(), raw.end(), "005-fork_0-1.txt") != raw.end());
	CHECK(std::find(raw.begin(), raw.end(), "001-warmup-0.txt") != raw.end());
	std::string runJson, log;
	CHECK(rb::ReadFile(dir + "/run.json", &runJson)
		&& runJson.find("\"throttle_suspect\":true") != std::string::npos
		&& runJson.find("\"kit_id\":") != std::string::npos);
	CHECK(rb::ReadFile(dir + "/log.txt", &log) && log.find("== Summary per suite") != std::string::npos
		&& log.find("us_per_fork") != std::string::npos && log.find("DONE           OK") != std::string::npos);
	struct stat info;
	CHECK(stat((dir + "/tmp").c_str(), &info) != 0);
	CHECK(stat((kit.root + "/bench.lock").c_str(), &info) != 0);
	std::string request;
	CHECK(rb::ReadFile(dir + "/state/request", &request)
		&& request.find("suites=kernel\ntier=quick\nlabel=t1\n") == 0);
	CHECK(fixture.Output().find("[005/009] kernel   fork_0") != std::string::npos);
	if (ledger.size() != 9)
		fprintf(stderr, "  ledger has %zu lines\n", ledger.size());
}


void
TestRunRefusals()
{
	FakeKit kit;
	{
		RunFixture fixture(kit);
		fixture.context.settings = rb::Settings::FromMap({{"run_root", kit.root + "/root"}});
		CHECK(fixture.Run(Request()) == rb::kExitRefused);
		CHECK(fixture.Output().find("machine_name") != std::string::npos);
	}
	{
		RunFixture fixture(kit);
		CHECK(fixture.Run(Request({"nosuchsuite"})) == rb::kExitRefused);
	}
	{
		// Lock held (shell-harness style): BUSY, nothing run, lock left alone.
		RunFixture fixture(kit);
		mkdir((kit.root + "/bench.lock").c_str(), 0755);
		rb::WriteFile(kit.root + "/bench.lock/owner", "suite.sh run=X\n");
		CHECK(fixture.Run(Request()) == rb::kExitBusy);
		CHECK(fixture.Output().find("BUSY") != std::string::npos
			&& fixture.Output().find("suite.sh run=X") != std::string::npos);
		CHECK(rb::ListNames(fixture.runs).empty());
		std::string owner;
		CHECK(rb::ReadFile(kit.root + "/bench.lock/owner", &owner) && owner == "suite.sh run=X\n");
		rb::RemoveTree(kit.root + "/bench.lock");
	}
	{
		// Foreign load at start: BUSY, lock released.
		RunFixture fixture(kit);
		fixture.platform.foreignMarker = kit.root + "/foreign";
		fixture.platform.consumeMarker = false;
		rb::WriteFile(fixture.platform.foreignMarker, "");
		CHECK(fixture.Run(Request()) == rb::kExitBusy);
		CHECK(fixture.Output().find("foreign load") != std::string::npos);
		struct stat info;
		CHECK(stat((kit.root + "/bench.lock").c_str(), &info) != 0);
		CHECK(rb::ListNames(fixture.runs).empty());
		unlink(fixture.platform.foreignMarker.c_str());
	}
}


void
TestRunContamination()
{
	{
		// A foreign team seen once after a rep: retried, second attempt clean.
		FakeKit kit;
		kit.suites.clear();
		std::string marker = kit.root + "/foreign";
		kit.AddSuite("{kit}/dirty " + marker);
		RunFixture fixture(kit);
		fixture.platform.foreignMarker = marker;
		fixture.context.runnerTuning.monitorTickUs = 10000000;
		CHECK(fixture.Run(Request({"extra"})) == rb::kExitOk);
		std::vector<std::string> ledger = fixture.Lines("ledger.tsv");
		if (Count(ledger, "\textra\tx\t1\t1\t0\t") != 1) {
			for (const std::string& line : ledger)
				fprintf(stderr, "  ledger: %s\n", line.c_str());
		}
		CHECK(Count(ledger, "\textra\tx\t1\t1\t0\t") == 1);		// attempt 1, not final
		CHECK(Count(ledger, "\textra\tx\t1\t2\t1\t") == 1);		// attempt 2, final
		std::vector<std::string> rows = fixture.Lines("results.jsonl");
		CHECK(Count(rows, "\"bench\":\"x\",\"metric\":\"us_per_fork\"") == 1);
		CHECK(Count(rows, "\"attempt\":2") == 1 && Count(rows, "CONTAMINATED") == 0);
		std::vector<std::string> raw = rb::ListNames(fixture.RunDir() + "/raw");
		CHECK(std::find(raw.begin(), raw.end(), "004-x-1.txt") != raw.end()
			&& std::find(raw.begin(), raw.end(), "004-x-1.2.txt") != raw.end());
	}
	{
		// Contaminated every time: 3 attempts, the last one keeps the flag.
		FakeKit kit;
		kit.suites.clear();
		std::string marker = kit.root + "/foreign";
		kit.AddSuite("{kit}/dirty " + marker);
		setenv("ALWAYS", "1", 1);
		RunFixture fixture(kit);
		fixture.platform.foreignMarker = marker;
		fixture.context.runnerTuning.monitorTickUs = 10000000;
		CHECK(fixture.Run(Request({"extra"})) == rb::kExitOk);
		unsetenv("ALWAYS");
		std::vector<std::string> ledger = fixture.Lines("ledger.tsv");
		CHECK(Count(ledger, "\textra\tx\t1\t") == 3);
		std::vector<std::string> rows = fixture.Lines("results.jsonl");
		CHECK(Count(rows, "\"attempt\":3") == 1 && Count(rows, "CONTAMINATED") == 1);
	}
	{
		// Idle check fails: the whole suite block is CONTAMINATED and not retried.
		FakeKit kit;
		RunFixture fixture(kit);
		fixture.platform.busyFraction = 0.5;
		fixture.context.runnerTuning.idleTries = 2;
		CHECK(fixture.Run(Request()) == rb::kExitOk);
		std::vector<std::string> rows = fixture.Lines("results.jsonl");
		CHECK(Count(rows, "\"bench\":\"fork_0\"") == 3);
		CHECK(Count(rows, "CONTAMINATED") == 5);		// 5 bench rows, not the sentinels
		std::vector<std::string> ledger = fixture.Lines("ledger.tsv");
		CHECK(Count(ledger, "tries=2") == 1 && Count(ledger, "\tidle\t") == 1
			&& ledger.size() == 9);
		std::string log;
		rb::ReadFile(fixture.RunDir() + "/log.txt", &log);
		CHECK(log.find("block CONTAMINATED") != std::string::npos);
	}
}


void
TestRunTimeoutCrash()
{
	FakeKit kit;
	kit.suites.clear();
	kit.AddSuite("{kit}/sleeper", 1);
	rb::SuiteSpec crash = kit.suites.back();
	crash.name = "crashy";
	crash.benches[0].tiers["quick"].command = "{kit}/crasher";
	kit.suites.push_back(crash);
	RunFixture fixture(kit);
	rb::Platform clock;
	int64_t start = clock.Now();
	CHECK(fixture.Run(Request({"extra", "crashy"})) == rb::kExitOk);
	CHECK(clock.Now() - start < 10000000);		// the 30 s sleeper was killed
	std::vector<std::string> rows = fixture.Lines("results.jsonl");
	CHECK(Count(rows, "\"suite\":\"extra\",\"suite_version\":3") == 1);
	CHECK(Count(rows, "TIMEOUT") == 1 && Count(rows, "\"metric\":\"no_data\"") == 2);
	CHECK(Count(rows, "\"CRASH\"") == 1);
	std::string crashes;
	CHECK(rb::ReadFile(fixture.RunDir() + "/crashes.txt", &crashes)
		&& crashes.find("signal=11") != std::string::npos);
}


void
TestRunInterruptResume()
{
	FakeKit kit;
	kit.suites.clear();
	std::string marker = kit.root + "/slow-started";
	kit.AddSuite("{kit}/slow " + marker, 60, 2);
	RunFixture fixture(kit);

	// Stop while the first slow rep runs.
	std::atomic<bool> quit(false);
	std::thread stopper([&]() {
		struct stat info;
		while (!quit && stat(marker.c_str(), &info) != 0)
			usleep(5000);
		if (!quit)
			rb::Runner::RequestStop();
	});
	int result = fixture.Run(Request({"extra"}));
	quit = true;
	stopper.join();
	CHECK(result == rb::kExitInterrupted);
	std::string dir = fixture.RunDir();
	std::string done;
	CHECK(rb::ReadFile(dir + "/DONE", &done) && done.compare(0, 19, "ABORTED interrupted") == 0);
	std::vector<std::string> ledger = fixture.Lines("ledger.tsv");
	CHECK(Count(ledger, "interrupted") == 1);
	struct stat info;
	CHECK(stat((kit.root + "/bench.lock").c_str(), &info) != 0);
	rb::Runner::ClearStop();

	// Resume: the interrupted step runs again, the finished ones do not.
	rb::RunRequest resume;
	resume.resumeId = dir.substr(dir.rfind('/') + 1);
	CHECK(fixture.Run(resume) == rb::kExitOk);
	CHECK(rb::ReadFile(dir + "/DONE", &done) && done.compare(0, 3, "OK ") == 0);
	ledger = fixture.Lines("ledger.tsv");
	CHECK(Count(ledger, "\twarmup\t") == 1);
	CHECK(Count(ledger, "\textra\tx\t1\t") == 2);		// interrupted + rerun
	std::vector<std::string> rows = fixture.Lines("results.jsonl");
	CHECK(Count(rows, "\"metric\":\"us_per_fork\",\"value\":7") == 2);
	CHECK(fixture.Output().find("(done before resume)") != std::string::npos);

	// A completed run cannot be resumed; neither can an unknown one.
	CHECK(fixture.Run(resume) == rb::kExitRefused);
	resume.resumeId = "nosuchrun";
	CHECK(fixture.Run(resume) == rb::kExitRefused);
}


#ifdef __HAIKU__
void
TestKernelManifestFile(const std::string& fixtures)
{
	// The shipped manifest, parsed by libroot (repo layout: tests/fixtures -> kits/suites).
	std::string text;
	if (!rb::ReadFile(fixtures + "/../../kits/suites/kernel", &text)) {
		fprintf(stderr, "  note: kits/suites/kernel not found next to the fixtures; skipped\n");
		return;
	}
	rb::SettingsNode root;
	rb::SuiteSpec suite;
	std::string error;
	CHECK(rb::ParseDriverSettingsTree(text, &root));
	CHECK(rb::SuiteFromTree(root, &suite, &error));
	CHECK(suite.name == "kernel" && suite.benches.size() == 6 && suite.kitItems.size() == 5);
	CHECK(suite.ClassOf("libcall_ns") == "info" && suite.ClassOf("syscall_ns") == "verdict");
	for (const rb::BenchSpec& bench : suite.benches) {
		CHECK(rb::HasParser(bench.parser));
		CHECK(bench.tiers.count("smoke") == 1);
	}
	CHECK(suite.benches[3].tiers.at("quick").command == "{kit}/forkbenchTest 200 0");
	CHECK(suite.benches[4].tiers.count("quick") == 0);
}
#endif



// ---- stage 4: clock check, processes/parallel, capabilities, overlay ----

std::string
RunJson(RunFixture& fixture)
{
	std::string text;
	rb::ReadFile(fixture.RunDir() + "/run.json", &text);
	return text;
}


void
TestRunClock()
{
	{
		// NTP answers, clock rate right: ntp-checked, no CLOCK_* flag.
		FakeKit kit;
		RunFixture fixture(kit);
		fixture.platform.network = true;
		CHECK(fixture.Run(Request()) == rb::kExitOk);
		std::string json = RunJson(fixture);
		CHECK(json.find("\"status\":\"ntp-checked\"") != std::string::npos);
		CHECK(json.find("\"skew\":false") != std::string::npos);
		CHECK(fixture.platform.ntpQueries == 2);
		std::vector<std::string> rows = fixture.Lines("results.jsonl");
		CHECK(rows.size() == 7 && Count(rows, "CLOCK_") == 0);
		std::string start;
		CHECK(rb::ReadFile(fixture.RunDir() + "/state/ntp_start", &start)
			&& start.compare(0, 11, "192.0.2.123") == 0);
	}
	{
		// The server's clock runs 1 % faster: every row CLOCK_SKEW.
		FakeKit kit;
		RunFixture fixture(kit);
		fixture.platform.network = true;
		fixture.platform.clockFactor = 1.01;
		CHECK(fixture.Run(Request()) == rb::kExitOk);
		std::vector<std::string> rows = fixture.Lines("results.jsonl");
		CHECK(Count(rows, "CLOCK_SKEW") == 7 && Count(rows, "CLOCK_UNCHECKED") == 0);
		CHECK(RunJson(fixture).find("\"skew\":true") != std::string::npos);
	}
	{
		// No network: skipped silently, CLOCK_UNCHECKED with the reason.
		FakeKit kit;
		RunFixture fixture(kit);
		CHECK(fixture.Run(Request()) == rb::kExitOk);
		CHECK(Count(fixture.Lines("results.jsonl"), "CLOCK_UNCHECKED") == 7);
		CHECK(RunJson(fixture).find("\"reason\":\"no network: test platform without network\"")
			!= std::string::npos);
		CHECK(fixture.platform.ntpQueries == 0);
	}
	{
		// ntp_server - disables the check.
		FakeKit kit;
		RunFixture fixture(kit);
		fixture.platform.network = true;
		fixture.context.settings = rb::Settings::FromMap({{"machine_name", "test box"},
			{"run_root", kit.root + "/root"}, {"lock", kit.root + "/bench.lock"},
			{"ntp_server", "-"}});
		CHECK(fixture.Run(Request()) == rb::kExitOk);
		CHECK(RunJson(fixture).find("disabled in the settings") != std::string::npos);
		CHECK(fixture.platform.ntpQueries == 0);
	}
	{
		// DNS does not answer: the run does not hang; unchecked with reason dns-timeout.
		FakeKit kit;
		RunFixture fixture(kit);
		fixture.platform.network = true;
		fixture.platform.dnsHangs = true;
		CHECK(fixture.Run(Request()) == rb::kExitOk);
		CHECK(RunJson(fixture).find("\"reason\":\"dns-timeout") != std::string::npos);
		CHECK(fixture.platform.ntpQueries == 0);
		CHECK(Count(fixture.Lines("results.jsonl"), "CLOCK_UNCHECKED") == 7);
	}
	{
		// No answer: unchecked, reason recorded, no retry.
		FakeKit kit;
		RunFixture fixture(kit);
		fixture.platform.network = true;
		fixture.platform.ntpAnswers = false;
		CHECK(fixture.Run(Request()) == rb::kExitOk);
		CHECK(RunJson(fixture).find("no answer within 2 s") != std::string::npos);
		CHECK(fixture.platform.ntpQueries == 1);
		CHECK(Count(fixture.Lines("results.jsonl"), "CLOCK_UNCHECKED") == 7);
	}
}


void
TestRunProcessesParallel()
{
	FakeKit kit;
	kit.suites.clear();
	rb::SuiteSpec suite;
	suite.name = "multi";
	suite.version = 1;
	rb::BenchSpec min3;
	min3.id = "min3";
	min3.parser = "alpha";
	min3.processes = 3;
	min3.tiers["quick"] = {1, "{kit}/counter"};
	rb::BenchSpec par;
	par.id = "par";
	par.parser = "wall";
	par.parallel = 0;	// ncpu (2 in the fixture's facts)
	par.tiers["quick"] = {1, "{kit}/nap {i}"};
	rb::BenchSpec parFail;
	parFail.id = "parfail";
	parFail.parser = "wall";
	parFail.parallel = 2;
	parFail.tiers["quick"] = {1, "{kit}/failsome {i}"};
	suite.benches = {min3, par, parFail};
	kit.suites.push_back(suite);
	RunFixture fixture(kit);
	CHECK(fixture.Run(Request({"multi"})) == rb::kExitOk);
	std::string raw;
	CHECK(rb::ReadFile(fixture.RunDir() + "/raw/004-min3-1.txt", &raw)
		&& Count(std::vector<std::string>{raw}, "us/op") == 1 && raw.find("30.0") != std::string::npos
		&& raw.find("10.0") != std::string::npos && raw.find("20.0") != std::string::npos);
	std::vector<std::string> rows = fixture.Lines("results.jsonl");
	CHECK(Count(rows, "\"metric\":\"overlay/Row_A\",\"value\":10,") == 1);	// min of 3 processes
	bool copies = rb::ReadFile(fixture.RunDir() + "/raw/005-par-1.txt", &raw)
		&& raw.find("copy 1") != std::string::npos && raw.find("copy 2") != std::string::npos;
	CHECK(copies);
	if (!copies)
		fprintf(stderr, "  raw/005-par-1.txt: [%s]; ledger:\n%s\n", raw.c_str(),
			[&]() { std::string l; rb::ReadFile(fixture.RunDir() + "/ledger.tsv", &l); return l; }().c_str());
	double wall = -1;
	for (const std::string& row : rows) {
		size_t at = row.find("\"bench\":\"par\",\"metric\":\"wall_s\",\"value\":");
		if (at != std::string::npos)
			wall = atof(row.c_str() + row.find("\"value\":", at) + 8);
	}
	CHECK(wall >= 0.9 && wall < 1.9);	// two 1 s copies at once, not one after the other
	CHECK(Count(rows, "\"bench\":\"par\",\"metric\":\"user_s\"") == 1
		&& Count(rows, "\"bench\":\"par\",\"metric\":\"sys_s\"") == 1);
	CHECK(Count(rows, "\"bench\":\"parfail\",\"metric\":\"no_data\"") == 1);	// a copy failed
	std::vector<std::string> ledger = fixture.Lines("ledger.tsv");
	CHECK(Count(ledger, "\tparfail\t") == 1 && Count(ledger, "\t1\t0\t-\t") >= 1);
}


void
TestRunCapabilities()
{
	FakeKit kit;
	kit.suites.clear();
	rb::SuiteSpec gui;
	gui.name = "gui";
	gui.version = 1;
	gui.requiredCaps = {"desktop"};
	rb::BenchSpec window;
	window.id = "window";
	window.parser = "fork";
	window.tiers["quick"] = {2, "{kit}/forkbenchTest 1"};
	gui.benches = {window};
	rb::SuiteSpec tools;
	tools.name = "tools";
	tools.version = 1;
	rb::BenchSpec missing;
	missing.id = "missing";
	missing.parser = "fork";
	missing.tiers["quick"] = {1, "nosuchprogram-rb -x"};
	rb::BenchSpec zip;
	zip.id = "zip";
	zip.parser = "fork";
	zip.requiredCaps = {"7z"};
	zip.tiers["quick"] = {1, "7z b"};
	rb::BenchSpec shell;
	shell.id = "shell";
	shell.parser = "fork";
	shell.tiers["quick"] = {1, "sh -c echo_Time:_5_microseconds."};
	tools.benches = {missing, zip, shell};
	kit.suites = {gui, tools};
	RunFixture fixture(kit);	// facts: no desktop, no 7z
	CHECK(fixture.Run(Request({"gui", "tools"})) == rb::kExitOk);
	std::vector<std::string> rows = fixture.Lines("results.jsonl");
	CHECK(Count(rows, "SKIP:no-cap:desktop") == 2);
	CHECK(Count(rows, "SKIP:no-cap:nosuchprogram-rb") == 1);
	CHECK(Count(rows, "SKIP:no-cap:7z") == 1);
	CHECK(Count(rows, "\"bench\":\"shell\"") == 1);	// sh found in PATH and run
	std::vector<std::string> plan;
	std::string text;
	rb::ReadFile(fixture.RunDir() + "/state/plan.tsv", &text);
	CHECK(text.find("idle\tgui") == std::string::npos);	// no sentinel/idle for a skipped suite
	CHECK(text.find("idle\ttools") != std::string::npos);
	CHECK(text.find("/sh -c") != std::string::npos);	// resolved to a full path
}


void
TestRunOverlay()
{
	{
		// A/A overlay: the overlay holds the same libraries as the system.
		FakeKit kit;
		std::string overlay = kit.root + "/overlay";
		rb::MakeDirectories(overlay);
		rb::WriteFile(overlay + "/librbtesta.so", "liba-v1");
		rb::WriteFile(overlay + "/librbtestb.so", "libb-v1");
		RunFixture fixture(kit);
		rb::RunRequest request = Request();
		request.campaign = "ov";
		request.overlayDir = overlay;
		request.order = "ABBA";
		rb::RunRequest noCampaign = request;
		noCampaign.campaign.clear();
		noCampaign.side = "B";
		CHECK(fixture.Run(noCampaign) == rb::kExitUsage);
		FILE* out = fopen(fixture.outPath.c_str(), "w");
		fixture.context.out = out;
		fixture.context.err = out;
		fixture.context.suites = kit.suites;
		CHECK(rb::ExecuteOverlayCampaign(request, fixture.context) == rb::kExitOk);
		fclose(out);
		std::vector<std::string> names = rb::ListNames(fixture.runs);
		CHECK(names.size() == 4);
		std::vector<std::unique_ptr<rb::RunData>> runs;
		std::vector<const rb::RunData*> a, b;
		for (const std::string& name : names) {
			std::unique_ptr<rb::RunData> run(new rb::RunData);
			std::string error;
			CHECK(rb::LoadRun(fixture.runs + "/" + name, rb::LoadOptions(), run.get(), &error));
			CHECK(run->mode == "overlay" && run->identity.count("overlay:librbtesta.so") == 1);
			std::string json;
			rb::ReadFile(fixture.runs + "/" + name + "/run.json", &json);
			CHECK(json.find("\"applied\":true") != std::string::npos);
			if (json.find("\"applied\":true") == std::string::npos) {
				std::string probe, log;
				rb::ReadFile(fixture.runs + "/" + name + "/state/libprobe.txt", &probe);
				fprintf(stderr, "  %s mode/overlay: %s\n  probe: [%s]\n", name.c_str(),
					json.substr(json.find("\"mode\""), 300).c_str(), probe.c_str());
			}
			char real[PATH_MAX];	// the engine records resolved paths (/tmp is a link on Haiku)
			std::string realOverlay = realpath(overlay.c_str(), real) != nullptr ? real : overlay;
			if (run->side == "B")
				CHECK(json.find(realOverlay + "/librbtestb.so") != std::string::npos);
			else
				CHECK(json.find("syslib/librbtestb.so") != std::string::npos);
			(run->side == "A" ? a : b).push_back(run.get());
			runs.push_back(std::move(run));
		}
		CHECK(a.size() == 2 && b.size() == 2 && a[0]->block + a[1]->block == 3);
		rb::Comparison comparison = rb::Compare(a, b, rb::CompareOptions());
		CHECK(comparison.identity == "NO_CHANGE" && comparison.discarded.empty());
		CHECK(comparison.labels.count("IMPROVEMENT") == 0 && comparison.labels.count("REGRESSION") == 0);

		// A candidate library in the overlay: the identity shows it.
		rb::WriteFile(overlay + "/librbtestb.so", "libb-v2");
		request.campaign = "ov2";
		request.order = "AB";
		out = fopen(fixture.outPath.c_str(), "w");
		fixture.context.out = out;
		fixture.context.err = out;
		CHECK(rb::ExecuteOverlayCampaign(request, fixture.context) == rb::kExitOk);
		fclose(out);
		std::vector<std::unique_ptr<rb::RunData>> pair;
		for (const std::string& name : rb::ListNames(fixture.runs)) {
			std::unique_ptr<rb::RunData> run(new rb::RunData);
			std::string error;
			if (rb::LoadRun(fixture.runs + "/" + name, rb::LoadOptions(), run.get(), &error)
				&& run->campaign == "ov2")
				pair.push_back(std::move(run));
		}
		CHECK(pair.size() == 2);
		if (pair.size() == 2) {
			const rb::RunData* x = pair[0]->side == "A" ? pair[0].get() : pair[1].get();
			const rb::RunData* y = pair[0]->side == "A" ? pair[1].get() : pair[0].get();
			comparison = rb::Compare({x}, {y}, rb::CompareOptions());
			CHECK(comparison.identity.empty() && comparison.changedFiles.size() == 1
				&& comparison.changedFiles[0] == "overlay:librbtestb.so");
		}
	}
	{
		// The loader ignores LIBRARY_PATH: every B block is OVERLAY_NOT_APPLIED and discarded.
		FakeKit kit;
		std::string overlay = kit.root + "/overlay";
		rb::MakeDirectories(overlay);
		rb::WriteFile(overlay + "/librbtesta.so", "liba-v1");
		setenv("IGNORE_LP", "1", 1);
		RunFixture fixture(kit);
		rb::RunRequest request = Request();
		request.campaign = "bad";
		request.overlayDir = overlay;
		request.order = "AB";
		FILE* out = fopen(fixture.outPath.c_str(), "w");
		fixture.context.out = out;
		fixture.context.err = out;
		fixture.context.suites = kit.suites;
		CHECK(rb::ExecuteOverlayCampaign(request, fixture.context) == rb::kExitOk);
		fclose(out);
		unsetenv("IGNORE_LP");
		std::vector<std::unique_ptr<rb::RunData>> runs;
		std::vector<const rb::RunData*> a, b;
		for (const std::string& name : rb::ListNames(fixture.runs)) {
			std::unique_ptr<rb::RunData> run(new rb::RunData);
			std::string error;
			CHECK(rb::LoadRun(fixture.runs + "/" + name, rb::LoadOptions(), run.get(), &error));
			(run->side == "A" ? a : b).push_back(run.get());
			runs.push_back(std::move(run));
		}
		CHECK(b.size() == 1 && std::find(b[0]->runFlags.begin(), b[0]->runFlags.end(),
			"OVERLAY_NOT_APPLIED") != b[0]->runFlags.end());
		CHECK(a.size() == 1 && a[0]->runFlags.end() == std::find(a[0]->runFlags.begin(),
			a[0]->runFlags.end(), "OVERLAY_NOT_APPLIED"));
		rb::Comparison comparison = rb::Compare(a, b, rb::CompareOptions());
		CHECK(comparison.incomparable == "OVERLAY_NOT_APPLIED: no valid block on side B");
		CHECK(comparison.discarded.size() == 1);
		std::string log;
		rb::ReadFile(fixture.runs + "/" + b[0]->id + "/log.txt", &log);
		CHECK(log.find("OVERLAY_NOT_APPLIED: librbtesta.so came from") != std::string::npos);
	}
}



// ---- stage 5: campaigns, history, boot stamp ----

/** @brief Runs one kernel quick run with the given identity file and campaign side. */
int
CampaignRun(RunFixture& fixture, const std::string& kernel, const std::string& side,
	const std::string& campaign = "c1", const std::string& tier = "quick",
	std::vector<std::string> expect = {}, bool calibration = false)
{
	fixture.context.facts.Add("identity./boot/system/kernel_x86_64", kernel);
	fixture.context.facts.Add("identity./boot/system/lib/libroot.so", "libroot-1");
	rb::RunRequest request = Request();
	request.tier = tier;
	request.campaign = campaign;
	request.side = side;
	request.expect = expect;
	request.calibration = calibration;
	return fixture.Run(request);
}


rb::Campaign
ReadCampaign(RunFixture& fixture, const std::string& name)
{
	rb::Campaign campaign;
	std::string error;
	CHECK(rb::LoadCampaign(rb::CampaignPath(fixture.kit.root + "/root", name),
		rb::MiniParseDriverSettings, &campaign, &error));
	return campaign;
}


void
TestRunCampaign()
{
	FakeKit kit;
	RunFixture fixture(kit);
	CHECK(CampaignRun(fixture, "k-base", "A") == rb::kExitOk);
	rb::Campaign campaign = ReadCampaign(fixture, "c1");
	CHECK(campaign.tier == "quick" && campaign.suites == std::vector<std::string>{"kernel"}
		&& campaign.mode == "image" && campaign.order == "ABBAAB" && campaign.runs.size() == 1
		&& campaign.runs[0].identity == "ok" && campaign.runs[0].block == 1);
	CHECK(fixture.Output().find("next: side B, run 1 of 3") != std::string::npos);

	// A different tier or suite list is refused (SPEC §7.1).
	CHECK(CampaignRun(fixture, "k-base", "B", "c1", "smoke") == rb::kExitRefused);
	CHECK(fixture.Output().find("uses tier quick") != std::string::npos);

	CHECK(CampaignRun(fixture, "k-cand", "B") == rb::kExitOk);
	CHECK(CampaignRun(fixture, "k-cand", "B") == rb::kExitOk);
	CHECK(CampaignRun(fixture, "k-base", "A") == rb::kExitOk);
	campaign = ReadCampaign(fixture, "c1");
	CHECK(campaign.runs.size() == 4 && campaign.runs[3].block == 2 && campaign.runs[3].side == "A");
	for (const rb::CampaignRun& run : campaign.runs)
		CHECK(run.identity == "ok");
	// A side-A run whose identity differs from earlier side-A runs: CONFOUNDED.
	CHECK(CampaignRun(fixture, "k-other", "A") == rb::kExitOk);
	// A side-B run equal to side A: NO_CHANGE.
	CHECK(CampaignRun(fixture, "k-base", "B") == rb::kExitOk);
	campaign = ReadCampaign(fixture, "c1");
	CHECK(campaign.runs.size() == 6 && campaign.runs[4].identity == "CONFOUNDED"
		&& campaign.runs[5].identity == "NO_CHANGE" && campaign.NextIndex() == -1);

	// The campaign command shows it; report uses the campaign file.
	rb::CommandContext context;
	context.runRoot = kit.root + "/root";
	context.parseSettings = rb::MiniParseDriverSettings;
	context.suites = kit.suites;
	FILE* out = fopen(fixture.outPath.c_str(), "w");
	context.out = out;
	context.err = out;
	CHECK(rb::CampaignCommand({"c1"}, context) == 0);
	CHECK(rb::CampaignCommand({"c1", "--next"}, context) == 0);
	CHECK(rb::CampaignCommand({}, context) == 0);
	CHECK(rb::ReportCommand({"c1"}, context) == 0);
	fclose(out);
	std::string text = fixture.Output();
	CHECK(text.find("status       complete, 2 run(s) with an identity problem") != std::string::npos);
	CHECK(text.find("A(done) B(done) B(done) A(done) A(done) B(done)") != std::string::npos);
	CHECK(text.find("CONFOUNDED: identity differs within side A") != std::string::npos);

	// expect: the patch may change only libroot.so, but the kernel changed.
	CHECK(CampaignRun(fixture, "k-base", "A", "c2", "quick", {"libroot.so"}) == rb::kExitOk);
	CHECK(CampaignRun(fixture, "k-cand", "B", "c2") == rb::kExitOk);
	campaign = ReadCampaign(fixture, "c2");
	CHECK(campaign.expect == std::vector<std::string>{"libroot.so"}
		&& campaign.runs[1].identity == "CONFOUNDED");
	CHECK(fixture.Output().find("kernel_x86_64 changed, the campaign expects only libroot.so")
		!= std::string::npos);

	// A calibration campaign: equal identities are right, a difference is CONFOUNDED.
	CHECK(CampaignRun(fixture, "k-base", "A", "cal", "quick", {}, true) == rb::kExitOk);
	CHECK(CampaignRun(fixture, "k-base", "B", "cal") == rb::kExitOk);
	CHECK(CampaignRun(fixture, "k-base", "B", "cal") == rb::kExitOk);
	CHECK(CampaignRun(fixture, "k-base", "A", "cal") == rb::kExitOk);
	campaign = ReadCampaign(fixture, "cal");
	CHECK(campaign.calibration && campaign.runs.size() == 4);
	for (const rb::CampaignRun& run : campaign.runs)
		CHECK(run.identity == "ok");
	out = fopen(fixture.outPath.c_str(), "w");
	context.out = out;
	context.err = out;
	CHECK(rb::CalibrateCommand({"--campaign", "cal"}, context) == 0);
	fclose(out);
	CHECK(fixture.Output().find("kernel: 2 A/A pair(s)") != std::string::npos);

	// History: one line per run, each run once.
	int skipped;
	std::vector<rb::HistoryEntry> history = rb::ReadHistory(rb::HistoryPath(context.runRoot),
		&skipped);
	CHECK(history.size() == 12 && skipped == 0);
	if (!history.empty()) {
		CHECK(history[0].campaign == "c1" && history[0].side == "A"
			&& history[0].medians.count("kernel/fork_0/us_per_fork") == 1);
		CHECK(history[0].identityId != history[1].identityId);
	}
	out = fopen(fixture.outPath.c_str(), "w");
	context.out = out;
	CHECK(rb::HistoryCommand({"--metric", "kernel/fork_0/*"}, context) == 0);
	fclose(out);
	CHECK(fixture.Output().find("identity changed") != std::string::npos);
}


void
TestRunBootStamp()
{
	FakeKit kit;
	RunFixture fixture(kit);
	std::string root = kit.root + "/root";
	rb::MakeDirectories(root + "/boot");
	// A stamp of this boot (FakePlatform's BootId is "posix"), 5 s before now.
	int64_t now = fixture.platform.Now();
	rb::WriteFile(rb::StampPath(root), std::to_string(now - 5000000) + " posix\n");
	fixture.platform.syslog = kit.root + "/syslog";
	rb::WriteFile(fixture.platform.syslog, "KERN: Welcome to the Haiku boot loader!\n"
		"KERN: boot_timeline: loader_entry 700000 us (+0 us)\n"
		"KERN: boot_timeline: kernel_entry 1300000 us (+600000 us)\n");
	CHECK(fixture.Run(Request()) == rb::kExitOk);
	std::vector<std::string> rows = fixture.Lines("results.jsonl");
	CHECK(Count(rows, "\"suite\":\"boot\"") == 4);
	CHECK(Count(rows, "\"metric\":\"session_stamp_s\"") == 1
		&& Count(rows, "\"metric\":\"stamp_system_time_us\",\"value\":" + std::to_string(now - 5000000)) == 1);
	CHECK(Count(rows, "\"metric\":\"kernel_entry_s\",\"value\":1.3") == 1);
	CHECK(RunJson(fixture).find("\"stamp\":\"consumed\"") != std::string::npos);
	struct stat info;
	CHECK(stat(rb::StampPath(root).c_str(), &info) != 0);

	// The next run in the same boot has no stamp: no boot rows.
	rb::RemoveTree(root + "/runs");
	CHECK(fixture.Run(Request()) == rb::kExitOk);
	CHECK(Count(fixture.Lines("results.jsonl"), "\"suite\":\"boot\"") == 0);
	CHECK(RunJson(fixture).find("\"stamp\":\"none\"") != std::string::npos);

	// A stamp from another boot is set aside, not used.
	rb::RemoveTree(root + "/runs");
	rb::WriteFile(rb::StampPath(root), "1000 another-boot\n");
	CHECK(fixture.Run(Request()) == rb::kExitOk);
	CHECK(Count(fixture.Lines("results.jsonl"), "\"suite\":\"boot\"") == 0);
	CHECK(RunJson(fixture).find("\"stamp\":\"stale\"") != std::string::npos);
}



// ---- stage 6: browser steps ----

/** @brief A browser-like suite: one bench served by (fake) rb_httpd, memory sampled. */
rb::SuiteSpec
BrowserSuite()
{
	rb::SettingsNode root;
	root.children = {
		Node("name", {"browser"}),
		Node("version", {"1"}),
		Node("requires", {"desktop", "webkitlegacy"}),
		Node("kit_items", {"wklrun", "rb_httpd", "pages.sha256"}),
		Node("metric_class", {}, {Node("committed_mb", {"info"}),
			Node("peak_committed_mb", {"info"}), Node("iter_*", {"info"})}),
		Node("bench", {"speedometer31"}, {Node("parser", {"speedometer"}),
			Node("timeout_s", {"60"}), Node("httpd", {"yes"}), Node("memory", {"yes"}),
			TierNode("quick", 2, "{kit}/wklrun --settings {profile} --timeout 50 "
				"http://127.0.0.1:{port}/Speedometer3.1/?startAutomatically")}),
	};
	rb::SuiteSpec suite;
	std::string error;
	CHECK(rb::SuiteFromTree(root, &suite, &error));
	return suite;
}


void
TestRunBrowser(const std::string& fixtures)
{
	FakeKit kit;
	std::string pages = kit.kit + "/pages";
	rb::MakeDirectories(pages + "/renkubench");
	std::string sample;
	CHECK(rb::ReadFile(fixtures + "/browser/speedometer-perf780.txt", &sample));
	size_t log = sample.find("==== log\n") + 9;
	rb::WriteFile(pages + "/canned.log", sample.substr(log, sample.find("==== memory") - log));
	// rb_httpd stand-in: the real one's start line, the canned shim log, its exit line on TERM.
	WriteScript(kit.kit + "/rb_httpd",
		"while [ $# -gt 1 ]; do case $1 in --log) log=$2;; --root) root=$2;; esac; shift 2; done\n"
		"[ -n \"$RB_FAKE_NOLISTEN\" ] && exec sleep 30\n"
		"cp \"$root/canned.log\" \"$log\"\n"
		"trap 'echo \"rb_httpd served 7 request(s), 0 missing\"; exit 0' TERM\n"
		"echo 'rb_httpd listening 127.0.0.1:4242'\n"
		"sleep 30 & wait $!\n");
	// wklrun stand-in: needs its profile directory, shows the URL and the JSC option.
	WriteScript(kit.kit + "/wklrun",
		"[ \"$1\" = --settings ] && [ -d \"$2\" ] || { echo \"no profile dir: $2\"; exit 9; }\n"
		"echo \"wklrun start $5 jsc=$JSC_useDFGJIT profile=$2 entries=$(ls -A \"$2\" | wc -l)\"\n"
		"touch \"$2/cookies\" \"" + kit.root + "/profile-$(basename \"$2\")\"\n"
		"sleep 0.3\n"
		"echo 'wklrun done speedometer'\n");
	rb::WriteFile(kit.root + "/libWebKitLegacy.so.1", "webkit-v1");
	rb::WriteFile(kit.kit + "/kit.sha256", "1111  forkbenchTest\n2222  rb_sentinel\n"
		"3333  syscall_time\n4444  pages.sha256\n5555  rb_httpd\n6666  wklrun\n");
	kit.suites.push_back(BrowserSuite());

	RunFixture fixture(kit);
	fixture.context.facts.Add("desktop", "up");
	fixture.context.facts.Add("cap.webkitlegacy", kit.root + "/libWebKitLegacy.so.1");
	fixture.context.facts.Add("cap.javascriptcore", "absent");
	fixture.context.runnerTuning.memoryEveryTicks = 1;
	fixture.platform.memoryBytes = 123 * 1048576LL;
	rb::SettingsMap map = {{"machine_name", "test box"}, {"run_root", kit.root + "/root"},
		{"lock", kit.root + "/bench.lock"}, {"browser.jsc_env", "JSC_useDFGJIT=0"}};
	fixture.context.settings = rb::Settings::FromMap(map);
	CHECK(fixture.context.settings.UnknownKeys().empty());
	CHECK(fixture.Run(Request({"browser"})) == rb::kExitOk);

	std::vector<std::string> rows = fixture.Lines("results.jsonl");
	CHECK(Count(rows, "\"suite\":\"browser\"") == 2 * 14);
	CHECK(Count(rows, "\"metric\":\"score\",\"value\":7.863964512814668,\"unit\":\"runs/min\","
		"\"better\":\"higher\",\"class\":\"verdict\"") == 2);
	CHECK(Count(rows, "\"metric\":\"committed_mb\",\"value\":123,\"unit\":\"MB\",\"better\":"
		"\"lower\",\"class\":\"info\"") == 2);
	CHECK(fixture.platform.memoryReads >= 2);
	std::string raw;
	CHECK(rb::ReadFile(fixture.RunDir() + "/raw/004-speedometer31-1.txt", &raw));
	CHECK(raw.find("wklrun start http://127.0.0.1:4242/Speedometer3.1/?startAutomatically "
		"jsc=0 profile=" + fixture.RunDir() + "/tmp/profile-004-speedometer31-1") == 0);
	// Each rep gets its own empty profile directory (no state carried over).
	std::string raw2;
	CHECK(rb::ReadFile(fixture.RunDir() + "/raw/005-speedometer31-2.txt", &raw2));
	CHECK(raw.find(" entries=") != std::string::npos && raw2.find(" entries=") != std::string::npos);
	CHECK(std::stoi(raw.substr(raw.find(" entries=") + 9)) == 0
		&& std::stoi(raw2.substr(raw2.find(" entries=") + 9)) == 0);
	struct stat info;
	CHECK(stat((kit.root + "/profile-profile-004-speedometer31-1").c_str(), &info) == 0
		&& stat((kit.root + "/profile-profile-005-speedometer31-2").c_str(), &info) == 0);
	CHECK(raw.find("==== rb_httpd\nrb_httpd listening 127.0.0.1:4242\n"
		"rb_httpd served 7 request(s), 0 missing\n==== log\n") != std::string::npos);
	CHECK(raw.find("\n==== memory\nsamples=") != std::string::npos
		&& raw.find(" last_bytes=128974848 peak_bytes=128974848\n") != std::string::npos);
	// Side files merged and removed; the profile directory removed after the step.
	for (const std::string& name : rb::ListNames(fixture.RunDir() + "/raw"))
		CHECK(name.size() > 4 && name.compare(name.size() - 4, 4, ".txt") == 0);
	// Fingerprint and identity in run.json.
	std::string json = RunJson(fixture);
	CHECK(json.find("\"browser\":{\"fingerprint\":\"engine=webkitlegacy jit=jit "
		"jsc_env=JSC_useDFGJIT=0 served_from=rb_httpd-loopback\"") != std::string::npos);
	CHECK(json.find("\"identity." + kit.root + "/libWebKitLegacy.so.1\"") != std::string::npos);
	rb::RunData first;
	std::string error;
	CHECK(rb::LoadRun(fixture.RunDir(), rb::LoadOptions(), &first, &error));
	rename(fixture.RunDir().c_str(), (kit.root + "/run1").c_str());

	// Other JSC options: browser rows are not comparable (SPEC §8.6).
	map["browser.jsc_env"] = "JSC_useDFGJIT=1";
	fixture.context.settings = rb::Settings::FromMap(map);
	CHECK(fixture.Run(Request({"browser"})) == rb::kExitOk);
	rb::RunData second;
	CHECK(rb::LoadRun(fixture.RunDir(), rb::LoadOptions(), &second, &error));
	rb::LoadRun(kit.root + "/run1", rb::LoadOptions(), &first, &error);
	CHECK(!first.browser.empty() && first.browser != second.browser);
	first.side = "A";
	second.side = "B";
	rb::CompareOptions options;
	rb::Comparison comparison = rb::Compare({&first}, {&second}, options);
	bool refused = false;
	for (const rb::SuiteResult& suite : comparison.suites)
		refused = refused || (suite.name == "browser" && suite.refusal.find("INCOMPARABLE: browser") == 0);
	CHECK(refused);
	rb::RemoveTree(fixture.runs);

	// A setting that is not a JSC option is refused before anything runs.
	map["browser.jsc_env"] = "LD_PRELOAD=/x.so";
	fixture.context.settings = rb::Settings::FromMap(map);
	CHECK(fixture.Run(Request({"browser"})) != rb::kExitOk);
	CHECK(fixture.Output().find("not a JSC option") != std::string::npos);
	rb::RemoveTree(fixture.runs);
	map.erase("browser.jsc_env");
	fixture.context.settings = rb::Settings::FromMap(map);

	// rb_httpd that never listens: the step has no data, nothing hangs.
	fixture.context.runnerTuning.httpdStartUs = 300000;
	setenv("RB_FAKE_NOLISTEN", "1", 1);
	CHECK(fixture.Run(Request({"browser"})) == rb::kExitOk);
	unsetenv("RB_FAKE_NOLISTEN");
	rows = fixture.Lines("results.jsonl");
	CHECK(Count(rows, "\"metric\":\"no_data\"") == 2 && Count(rows, "\"metric\":\"score\"") == 0);
	CHECK(Count(fixture.Lines("ledger.tsv"), "rb_httpd did not start listening") == 2);
	rb::RemoveTree(fixture.runs);

	// Without WebKitLegacy: every browser bench is a SKIP:no-cap:webkitlegacy row.
	RunFixture bare(kit);
	bare.context.facts.Add("desktop", "up");
	bare.context.facts.Add("cap.webkitlegacy", "absent");
	CHECK(bare.Run(Request({"browser"})) == rb::kExitOk);
	rows = bare.Lines("results.jsonl");
	CHECK(Count(rows, "SKIP:no-cap:webkitlegacy") == 2);
	CHECK(RunJson(bare).find("\"browser\":{\"fingerprint\"") != std::string::npos);
}

}	// namespace


void
RunStage2Tests(const std::string& fixtures)
{
	TestParsers(fixtures);
	TestManifest();
	TestPlan();
	TestResults();
	TestThrottle();
	TestKitIds();
	TestLock();
	TestRunComplete();
	TestRunRefusals();
	TestRunContamination();
	TestRunTimeoutCrash();
	TestRunInterruptResume();
	TestRunClock();
	TestRunProcessesParallel();
	TestRunCapabilities();
	TestRunOverlay();
	TestRunCampaign();
	TestRunBootStamp();
	TestRunBrowser(fixtures);
#ifdef __HAIKU__
	TestKernelManifestFile(fixtures);
#endif
}
