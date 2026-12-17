/**
 * @file test_stage3.cpp
 * @brief Tests for the remaining parsers, JSON reading, manifests, run loading
 *        (schema 1 and 2), the verdict engine (SPEC §8), calibration, the
 *        compare/report/calibrate commands, and the A/A acceptance test on the
 *        Pi shell-harness runs of SPEC §8.2 (tests/fixtures/legacy).
 */
#include "Commands.h"
#include "Compare.h"
#include "FileUtil.h"
#include "Json.h"
#include "Manifest.h"
#include "Parsers.h"
#include "Platform.h"
#include "Report.h"
#include "Run.h"
#include "RunData.h"
#include "Settings.h"

#include "TestCheck.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <tuple>
#include <sys/stat.h>
#include <unistd.h>

namespace rb {
bool MiniParseDriverSettings(const std::string& text, SettingsNode* root);
}

namespace {

bool
Near(double a, double b, double tolerance = 1e-9)
{
	return std::fabs(a - b) <= tolerance * std::max(1.0, std::fabs(b));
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


std::map<std::string, rb::Measurement>
AsMap(const std::vector<rb::Measurement>& rows)
{
	std::map<std::string, rb::Measurement> map;
	for (const rb::Measurement& row : rows)
		map[row.metric] = row;
	return map;
}


std::string
TempDir()
{
	char path[] = "/tmp/rb_stage3_XXXXXX";
	char* made = mkdtemp(path);
	return made != nullptr ? made : "";
}


// ---- parsers (port of the Pi harness's tests/test_parse.py) ----

void
TestParsers(const std::string& fixtures)
{
	auto d = AsMap(rb::Parse("openssl", Fixture(fixtures, "openssl_sentinel.txt")));
	CHECK(d.size() == 1 && d.count("sha256_16k_mbps") == 1);
	CHECK(d["sha256_16k_mbps"].value > 50 && d["sha256_16k_mbps"].value < 500);
	CHECK(Near(d["sha256_16k_mbps"].value, 123.70472));

	d = AsMap(rb::Parse("7z", Fixture(fixtures, "7z_mt4.txt")));
	CHECK(d.size() == 3 && d.count("compress_mips") && d.count("decompress_mips")
		&& d.count("total_mips"));
	CHECK(d["compress_mips"].value == 4151 && d["decompress_mips"].value == 7442
		&& d["total_mips"].value == 5796);

	std::vector<rb::Measurement> rows = rb::Parse("memspeed",
		Fixture(fixtures, "memspeed_wall_8.txt"));
	d = AsMap(rows);
	CHECK(d.size() == 6);
	for (const char* key : {"write_32KiB", "write_1MiB", "write_8MiB", "read_32KiB",
			"read_1MiB", "read_8MiB"})
		CHECK(d.count(key) == 1);
	CHECK(Near(d["write_32KiB"].value, 6547.817) && Near(d["read_8MiB"].value, 3850.898));
	CHECK(rows.size() == 6 && rows[0].metric == "write_32KiB" && rows[5].metric == "read_8MiB");
	// memspeedTest (times()-based) output is nonsense on that kernel but must still parse.
	CHECK(!rb::Parse("memspeed", Fixture(fixtures, "memspeedTest_8.txt")).empty());

	d = AsMap(rb::Parse("libroot", Fixture(fixtures, "libroot_bench_--quick.txt")));
	CHECK(d.size() == 72 + 16 + 1);
	CHECK(d["memcpy_4KiB_gbps"].value == 9.221 && d["memcpy_4KiB_gbps"].unit == "GB/s"
		&& d["memcpy_4KiB_gbps"].better == "higher");
	CHECK(d["strcmp_16B_ns"].value == 28.35 && d["strcmp_16B_ns"].better == "lower");
	CHECK(d["memchr_16MiB_gbps"].value == 3.316);
	CHECK(d["malloc_4096B_t4_mops"].value == 0.333);
	CHECK(d["realloc_grow_ns"].value == 594.24);
	CHECK(rb::Parse("libroot", "malloc size=16 threads=1 ns_op=3\n").empty());	// no mops

	d = AsMap(rb::Parse("benchmark", Fixture(fixtures, "Benchmark_RandomLines_B_OP_COPY.txt")));
	CHECK(d["lines_per_s"].value == 6714.786 && Near(d["avg_iteration_ms"].value, 2.5));
	d = AsMap(rb::Parse("benchmark",
		Fixture(fixtures, "Benchmark_Strings_B_OP_COPY_--clipping.txt")));
	CHECK(d["glyphs_per_s"].value == 231150.15);
	CHECK(rb::ParseFlags("benchmark", "Test canceled early\nLines per second: 1\n")
		== std::vector<std::string>{"CANCELED"});
	CHECK(rb::ParseFlags("benchmark", Fixture(fixtures, "Benchmark_RandomLines_B_OP_COPY.txt"))
		.empty());

	std::string alpha = Fixture(fixtures, "AlphaCompositeBenchmark_1024_768_100.txt");
	d = AsMap(rb::Parse("alpha", alpha));
	CHECK(d.size() == 20);
	CHECK(d["overlay/FillRect_clear_+1"].value == 2040.0);
	CHECK(d["composite/Strip_bilinear"].value == 37454.4);
	// Min over concatenated runs (the processes = 3 pattern).
	std::string slower = alpha;
	slower.replace(slower.find("830.3 us/op"), 11, "900.0 us/op");
	slower.replace(slower.find("3846.1 us/op"), 12, "3000.0 us/op");
	d = AsMap(rb::Parse("alpha", slower + alpha));
	CHECK(d.size() == 20);
	CHECK(d["composite/FillRect_alpha_255"].value == 830.3);
	CHECK(d["overlay/FillRect_alpha_255"].value == 3000.0);

	d = AsMap(rb::Parse("ipcbench", Fixture(fixtures, "ipcbench.txt")));
	CHECK(d.size() == 13);
	CHECK(d["FillRect_x_N_then_one_Sync"].value == 3.59);
	CHECK(d["be_app->GetAppInfo"].value == 34.7);
	CHECK(d["BMessenger_lookup"].value == 92.6);
	CHECK(d.count("plain_BBitmap_400x300_create/delete") == 1 && d.count("PushState+PopState"));

	rows = rb::Parse("exact", Fixture(fixtures, "AlphaCompositeExactTest.txt"));
	d = AsMap(rows);
	CHECK(rows.size() == 2 && d["pass"].value == 1.0 && d["pass"].unit == "bool"
		&& d["pass"].better == "higher" && d["cases_differ"].value == 0
		&& d["cases_differ"].unit == "cases");
	CHECK(AsMap(rb::Parse("exact", "FAIL: 3 of 200 cases differ\n"))["pass"].value == 0);

	d = AsMap(rb::Parse("time", Fixture(fixtures, "compile_bench.txt")));
	CHECK(Near(d["wall_s"].value, 28.649) && Near(d["sys_s"].value, 21.162));
	d = AsMap(rb::Parse("time", Fixture(fixtures, "cc_single.txt")));
	CHECK(Near(d["wall_s"].value, 149.623) && Near(d["user_s"].value, 5.159));
	d = AsMap(rb::Parse("time", "x\nreal\t2m3.500s\nuser\t0m1.000s\nsys\t0m0.250s\n"));
	CHECK(Near(d["wall_s"].value, 123.5) && Near(d["sys_s"].value, 0.25));

	std::vector<std::string> names = rb::ParserNames();
	for (const char* name : {"openssl", "7z", "memspeed", "libroot", "benchmark", "alpha",
			"ipcbench", "exact", "time"})
		CHECK(std::find(names.begin(), names.end(), name) != names.end());
}


// ---- JSON ----

void
TestJson()
{
	rb::JsonValue value;
	std::string error;
	CHECK(rb::ParseJson("{\"a\":1.5,\"b\":\"x\\\"y\\u00e9\",\"c\":[true,null,\"z\"],"
		"\"d\":{\"e\":-2e3}}", &value, &error));
	CHECK(value.Number("a") == 1.5 && value.String("b") == "x\"y\xc3\xa9");
	CHECK(value.Get("c") != nullptr && value.Get("c")->array.size() == 3
		&& value.Get("c")->array[1].IsNull());
	CHECK(value.Get("d") != nullptr && value.Get("d")->Number("e") == -2000);
	CHECK(value.String("missing", "fallback") == "fallback");
	CHECK(!rb::ParseJson("{\"a\":}", &value, &error) && error.find("offset") != std::string::npos);
	CHECK(!rb::ParseJson("[1,2", &value, &error));
	CHECK(!rb::ParseJson("{\"a\":1} x", &value, &error));
}


// ---- manifests ----

bool
LoadManifests(const std::string& fixtures, std::vector<rb::SuiteSpec>* suites)
{
	std::string dir = fixtures + "/../../kits/suites";
	std::vector<std::string> names = rb::ListNames(dir);
	if (names.empty())
		return false;
	for (const std::string& name : names) {
		std::string text, error;
		rb::SettingsNode root;
		rb::SuiteSpec suite;
		bool ok = rb::ReadFile(dir + "/" + name, &text)
			&& rb::MiniParseDriverSettings(text, &root)
			&& rb::SuiteFromTree(root, &suite, &error);
		CHECK(ok);
		if (!ok) {
			fprintf(stderr, "  manifest %s: %s\n", name.c_str(), error.c_str());
			continue;
		}
		suites->push_back(suite);
	}
	return true;
}


#ifdef __HAIKU__
bool
SameTree(const rb::SettingsNode& a, const rb::SettingsNode& b)
{
	if (a.name != b.name || a.values != b.values || a.children.size() != b.children.size())
		return false;
	for (size_t i = 0; i < a.children.size(); i++) {
		if (!SameTree(a.children[i], b.children[i]))
			return false;
	}
	return true;
}
#endif


void
TestManifests(const std::string& fixtures, const std::vector<rb::SuiteSpec>& suites)
{
	CHECK(suites.size() == 5);
	std::map<std::string, const rb::SuiteSpec*> byName;
	for (const rb::SuiteSpec& suite : suites)
		byName[suite.name] = &suite;
	CHECK(byName.count("kernel") && byName.count("cpu") && byName.count("draw")
		&& byName.count("compile") && byName.count("browser"));
	if (byName.size() != 5)
		return;
	for (const rb::SuiteSpec& suite : suites) {
		for (const rb::BenchSpec& bench : suite.benches)
			CHECK(rb::HasParser(bench.parser));
	}
	const rb::SuiteSpec& cpu = *byName["cpu"];
	CHECK(cpu.ClassOf("malloc_64B_t4_ns") == "info" && cpu.ClassOf("malloc_64B_t1_ns") == "verdict");
	CHECK(cpu.ClassOf("memset_64KiB_gbps") == "info" && cpu.ClassOf("memset_1MiB_gbps") == "verdict");
	CHECK(cpu.ClassOf("realloc_grow_ns") == "info" && cpu.ClassOf("memmove_1MiB_ns") == "info");
	const rb::SuiteSpec& draw = *byName["draw"];
	CHECK(draw.ClassOf("avg_iteration_ms") == "info" && draw.ClassOf("lines_per_s") == "verdict");
	CHECK(draw.ClassOf("plain_BBitmap_400x300_create/delete") == "info"
		&& draw.ClassOf("PushState+PopState") == "info"
		&& draw.ClassOf("overlay/FillRect_alpha_255") == "verdict");
	bool gate = false;
	for (const rb::BenchSpec& bench : draw.benches) {
		gate = gate || (bench.id == "exact_test" && bench.gate);
		if (bench.id == "alpha_min3")
			CHECK(bench.processes == 3);
	}
	CHECK(gate);
	CHECK(byName["kernel"]->runnable && cpu.runnable && draw.runnable
		&& byName["compile"]->runnable);
	CHECK(byName["compile"]->ClassOf("user_s") == "info"
		&& byName["compile"]->ClassOf("wall_s") == "verdict");
	// browser (SPEC §5.4.6): verdicts only for score, frames and the page load times.
	const rb::SuiteSpec& browser = *byName["browser"];
	CHECK(browser.runnable && browser.requiredCaps
		== std::vector<std::string>({"desktop", "webkitlegacy"}));
	for (const char* metric : {"score", "frames", "jetstream_in_depth_ms"})
		CHECK(browser.ClassOf(metric) == "verdict");
	for (const char* metric : {"score_delta", "iter_3_total_ms", "Air_score", "tests",
			"worst_frame_ms", "duration_ms", "jetstream_in_depth_first_ms", "committed_mb",
			"peak_committed_mb"})
		CHECK(browser.ClassOf(metric) == "info");
	for (const rb::BenchSpec& bench : browser.benches) {
		CHECK(bench.httpd && bench.memory);
		CHECK(bench.tiers.count("browser") == 1 && bench.tiers.count("smoke") == 1);
		CHECK(bench.tiers.count("quick") == (bench.id == "jetstream22" ? 0u : 1u));
		for (const auto& tier : bench.tiers) {
			CHECK(tier.second.command.find("{kit}/wklrun --settings {profile} --timeout ") == 0
				&& tier.second.command.find("http://127.0.0.1:{port}/") != std::string::npos);
		}
	}
	CHECK(browser.benches.size() == 4);

	// kit_items must equal kits/suite-items.txt (the build-time list).
	std::string items;
	CHECK(rb::ReadFile(fixtures + "/../../kits/suite-items.txt", &items));
	std::istringstream lines(items);
	std::string line;
	int compared = 0;
	while (std::getline(lines, line)) {
		std::istringstream words(line);
		std::string suite, item;
		if (!(words >> suite) || suite[0] == '#')
			continue;
		std::vector<std::string> listed;
		while (words >> item)
			listed.push_back(item);
		std::vector<std::string> manifest = byName[suite]->kitItems;
		std::sort(listed.begin(), listed.end());
		std::sort(manifest.begin(), manifest.end());
		CHECK(listed == manifest);
		compared++;
	}
	CHECK(compared == 5);

#ifdef __HAIKU__
	// The test-only reader must agree with libroot on every shipped manifest.
	std::string dir = fixtures + "/../../kits/suites";
	for (const std::string& name : rb::ListNames(dir)) {
		std::string text;
		rb::SettingsNode mini, libroot;
		CHECK(rb::ReadFile(dir + "/" + name, &text) && rb::MiniParseDriverSettings(text, &mini)
			&& rb::ParseDriverSettingsTree(text, &libroot));
		bool same = SameTree(mini, libroot);
		CHECK(same);
		if (!same)
			fprintf(stderr, "  manifest %s: test reader and libroot disagree\n", name.c_str());
	}
#endif
}


// ---- verdict engine on synthetic runs ----

/** @brief A synthetic schema-2 run with identity, ids and clock as given. */
rb::RunData
Synthetic(const std::string& id, const std::string& kernelHash, bool clockChecked = true)
{
	rb::RunData run;
	run.id = id;
	run.machine = "m";
	run.arch = "arm64";
	run.cpuModel = "unknown";
	run.cpuCount = "4";
	run.ramMib = "3945";
	run.env = "bare-metal";
	run.frontend = "cli";
	run.tier = "quick";
	run.kitId = "kit";
	run.osBuild = "hrevX";
	run.clockChecked = clockChecked;
	if (!clockChecked)
		run.runFlags.push_back("CLOCK_UNCHECKED");
	run.identity = {{"/boot/system/kernel_arm64", kernelHash},
		{"/boot/system/lib/libroot.so", "libroot-1"}};
	for (const char* suite : {"kernel", "cpu", "draw", "sentinel"}) {
		run.suiteKit[suite] = std::string("kit-") + suite;
		run.suiteVersion[suite] = 1;
	}
	return run;
}


void
AddRows(rb::RunData* run, const std::string& suite, const std::string& bench,
	const std::string& metric, const std::string& better, std::vector<double> values,
	const std::string& klass = "verdict", std::vector<std::string> flags = {})
{
	int rep = 1;
	for (double value : values) {
		rb::ResultRow row;
		row.suite = suite;
		row.bench = bench;
		row.metric = metric;
		row.better = better;
		row.unit = "x";
		row.klass = klass;
		row.hasValue = true;
		row.value = value;
		row.rep = rep++;
		row.flags = flags;
		run->rows.push_back(row);
	}
}


const rb::MetricResult*
FindMetric(const rb::Comparison& comparison, const std::string& bench)
{
	for (const rb::SuiteResult& suite : comparison.suites) {
		for (const rb::MetricResult& metric : suite.metrics) {
			if (metric.bench == bench)
				return &metric;
		}
	}
	return nullptr;
}


std::string
Label(const rb::Comparison& comparison, const std::string& bench)
{
	const rb::MetricResult* metric = FindMetric(comparison, bench);
	return metric == nullptr ? "(missing)" : metric->label;
}


/** @brief The test_compare.py data, as 2 blocks of 3 reps per side, plus A/A calibration. */
struct VerdictFixture {
	std::vector<rb::RunData> runs;	// A1 A2 B1 B2, then A/A calibration runs
	std::string calibDir;

	VerdictFixture()
	{
		runs.push_back(Synthetic("A1", "k-base"));
		runs.push_back(Synthetic("A2", "k-base"));
		runs.push_back(Synthetic("B1", "k-cand"));
		runs.push_back(Synthetic("B2", "k-cand"));
		for (int i = 0; i < 2; i++) {
			rb::RunData& a = runs[i];
			rb::RunData& b = runs[2 + i];
			double shift = i * 0.001;
			// improvement: lower is better, candidate clearly lower
			AddRows(&a, "kernel", "fork_0", "us_per_fork", "lower", {800, 805, 810});
			AddRows(&b, "kernel", "fork_0", "us_per_fork", "lower", {700, 702, 705});
			// regression: higher is better, candidate clearly lower
			AddRows(&a, "cpu", "7z_mt1", "total_mips", "higher", {1800, 1805, 1798});
			AddRows(&b, "cpu", "7z_mt1", "total_mips", "higher", {1700, 1702, 1699});
			// overlap: far above the floor, one candidate rep inside the base range -> ?
			AddRows(&a, "kernel", "ctxbench", "mean_latency_us", "lower", {3.0, 3.0, 3.0});
			AddRows(&b, "kernel", "ctxbench", "mean_latency_us", "lower", {2.95, 30.0, 31.0});
			// noise: 0.5 % -> ~
			AddRows(&a, "kernel", "syscall_time", "us_per_syscall", "lower",
				{0.600 + shift, 0.601, 0.602});
			AddRows(&b, "kernel", "syscall_time", "us_per_syscall", "lower", {0.597, 0.598, 0.599});
			// the contaminated rep must be ignored
			AddRows(&b, "kernel", "syscall_time", "us_per_syscall", "lower", {1.0}, "verdict",
				{"CONTAMINATED"});
			// throttled suite on the candidate side
			AddRows(&a, "draw", "alpha", "overlay/FillRect", "lower", {3846, 3850, 3848});
			AddRows(&b, "draw", "alpha", "overlay/FillRect", "lower", {2000, 2001, 2002},
				"verdict", {"THROTTLE_SUSPECT"});
			AddRows(&a, "sentinel", "sentinel", "sha256_16k_mbps", "higher", {123.3}, "info");
			AddRows(&b, "sentinel", "sentinel", "sha256_16k_mbps", "higher", {123.1}, "info");
		}
		// A/A calibration: two pairs of base-like runs with small differences.
		for (int pair = 0; pair < 2; pair++) {
			for (int side = 0; side < 2; side++) {
				rb::RunData run = Synthetic("C" + std::to_string(pair) + std::to_string(side),
					"k-cal" + std::to_string(pair));
				double d = side * 0.002;
				AddRows(&run, "kernel", "fork_0", "us_per_fork", "lower", {800, 805 + d, 810});
				AddRows(&run, "kernel", "ctxbench", "mean_latency_us", "lower", {3.0, 3.0, 3.0 + d});
				AddRows(&run, "kernel", "syscall_time", "us_per_syscall", "lower",
					{0.600, 0.601 + d / 100, 0.602});
				AddRows(&run, "cpu", "7z_mt1", "total_mips", "higher", {1800, 1805 + d, 1798});
				AddRows(&run, "draw", "alpha", "overlay/FillRect", "lower", {3846, 3850, 3848 + d});
				runs.push_back(run);
			}
		}
		calibDir = TempDir();
		std::vector<std::pair<const rb::RunData*, const rb::RunData*>> pairs = {
			{&runs[4], &runs[5]}, {&runs[6], &runs[7]}};
		for (const char* suite : {"kernel", "cpu", "draw"}) {
			rb::Calibration calibration;
			std::string error;
			bool ok = rb::Calibrate(pairs, suite, &calibration, &error);
			CHECK(ok);
			if (!ok)
				fprintf(stderr, "  calibrate %s: %s\n", suite, error.c_str());
			std::string dir = calibDir + "/" + calibration.fingerprint;
			rb::MakeDirectories(dir);
			rb::WriteFile(dir + "/" + suite, rb::FormatCalibration(calibration));
		}
	}

	~VerdictFixture() { rb::RemoveTree(calibDir); }

	rb::Comparison Compare(std::vector<const rb::RunData*> a, std::vector<const rb::RunData*> b,
		bool calibrated = true, bool timekeeping = false)
	{
		rb::CompareOptions options;
		options.calibDir = calibrated ? calibDir : "";
		options.timekeeping = timekeeping;
		return rb::Compare(a, b, options);
	}

	rb::Comparison Compare(bool calibrated = true)
	{
		return Compare({&runs[0], &runs[1]}, {&runs[2], &runs[3]}, calibrated);
	}
};


void
TestOldRule()
{
	// Port of test_compare.py: compare.py's rule on one run per side.
	auto summary = [](std::vector<double> values) { return rb::Summarize(values); };
	double gain;
	CHECK(rb::OldRuleVerdict(summary({800, 805, 810}), summary({700, 702, 705}), "lower",
		false, &gain) == "IMPROVEMENT" && gain > 0);
	CHECK(rb::OldRuleVerdict(summary({1800, 1805, 1798}), summary({1700, 1702, 1699}), "higher",
		false, &gain) == "REGRESSION" && gain < 0);
	CHECK(rb::OldRuleVerdict(summary({3.0, 3.0, 3.0}), summary({2.95, 30.0, 31.0}), "lower",
		false, &gain) == "?");
	CHECK(rb::OldRuleVerdict(summary({0.600, 0.601, 0.602}), summary({0.597, 0.598, 0.599}),
		"lower", false, &gain) == "~");
	CHECK(rb::OldRuleVerdict(summary({3846, 3850, 3848}), summary({2000, 2001, 2002}), "lower",
		true, &gain) == "THROTTLE");
	CHECK(rb::OldRuleVerdict(summary({123.3}), summary({123.1}), "higher", false, &gain) == "~");
}


void
TestVerdicts()
{
	VerdictFixture fixture;
	rb::Comparison comparison = fixture.Compare();
	CHECK(comparison.incomparable.empty() && comparison.identity.empty());
	CHECK(comparison.changedFiles.size() == 1);
	CHECK(Label(comparison, "fork_0") == "IMPROVEMENT");
	CHECK(FindMetric(comparison, "fork_0")->gain > 0);			// lower us = positive gain
	CHECK(Label(comparison, "7z_mt1") == "REGRESSION");
	CHECK(FindMetric(comparison, "7z_mt1")->gain < 0);
	CHECK(Label(comparison, "ctxbench") == "?");
	CHECK(Label(comparison, "syscall_time") == "~");
	CHECK(Label(comparison, "alpha") == "THROTTLE");
	CHECK(Label(comparison, "sentinel") == "(missing)");			// never compared
	const rb::MetricResult* syscall = FindMetric(comparison, "syscall_time");
	CHECK(syscall->b.n == 6 && syscall->blocksA == 2 && syscall->blocksB == 2);	// contaminated ignored
	for (const rb::SuiteResult& suite : comparison.suites) {
		if (suite.name == "kernel")
			CHECK(suite.ignored == 2 && suite.calibrated && suite.aaEligible == 3);
		if (suite.name == "draw")
			CHECK(suite.refusal == "THROTTLE" && suite.flaggedThrottle == 6);
	}

	// No calibration: gains shown, no verdicts (V8, SPEC §8.4).
	comparison = fixture.Compare(false);
	CHECK(Label(comparison, "fork_0") == "uncalibrated" && FindMetric(comparison, "fork_0")->hasGain);

	// One block per side: blocks<2 (V3).
	comparison = fixture.Compare({&fixture.runs[0]}, {&fixture.runs[2]});
	CHECK(Label(comparison, "fork_0") == "blocks<2");

	// n < 3: one rep per side in one block each.
	rb::RunData a = Synthetic("a", "k1"), b = Synthetic("b", "k2");
	AddRows(&a, "kernel", "fork_0", "us_per_fork", "lower", {800});
	AddRows(&b, "kernel", "fork_0", "us_per_fork", "lower", {700});
	comparison = fixture.Compare({&a}, {&b});
	CHECK(Label(comparison, "fork_0") == "n<3");
	CHECK(FindMetric(comparison, "fork_0")->reasons.size() == 2);	// n<3, blocks<2 (calibrated)

	// Identity: same files -> NO_CHANGE; verdicts withheld.
	std::vector<rb::RunData> same = {fixture.runs[0], fixture.runs[1], fixture.runs[2],
		fixture.runs[3]};
	same[2].identity = same[0].identity;
	same[3].identity = same[0].identity;
	comparison = fixture.Compare({&same[0], &same[1]}, {&same[2], &same[3]});
	CHECK(comparison.identity == "NO_CHANGE");
	CHECK(Label(comparison, "fork_0") == "withheld" && Label(comparison, "ctxbench") == "withheld");
	CHECK(Label(comparison, "syscall_time") == "~");
	// A side whose runs differ -> CONFOUNDED.
	same[1].identity["/boot/system/lib/libbe.so"] = "x";
	comparison = fixture.Compare({&same[0], &same[1]}, {&same[2], &same[3]});
	CHECK(comparison.identity.compare(0, 10, "CONFOUNDED") == 0);

	// Fingerprint (SPEC §8.6): different machine -> whole comparison refused.
	std::vector<rb::RunData> other = {fixture.runs[0], fixture.runs[1], fixture.runs[2],
		fixture.runs[3]};
	other[3].machine = "other";
	comparison = fixture.Compare({&other[0], &other[1]}, {&other[2], &other[3]});
	CHECK(comparison.incomparable == "INCOMPARABLE: machine");
	CHECK(Label(comparison, "fork_0") == "INCOMPARABLE: machine");
	other[3].machine = "m";
	other[3].tier = "full";
	comparison = fixture.Compare({&other[0], &other[1]}, {&other[2], &other[3]});
	CHECK(comparison.incomparable == "INCOMPARABLE: tier");
	// suite_kit of one suite differs: only that suite is refused.
	other[3].tier = "quick";
	other[3].suiteKit["kernel"] = "kit-other";
	comparison = fixture.Compare({&other[0], &other[1]}, {&other[2], &other[3]});
	CHECK(comparison.incomparable.empty());
	CHECK(Label(comparison, "fork_0") == "INCOMPARABLE: suite_kit");
	CHECK(Label(comparison, "7z_mt1") == "REGRESSION");
	// frontend matters for draw only.
	other[3].suiteKit["kernel"] = "kit-kernel";
	other[3].frontend = "gui";
	comparison = fixture.Compare({&other[0], &other[1]}, {&other[2], &other[3]});
	CHECK(Label(comparison, "alpha") == "INCOMPARABLE: frontend");
	CHECK(Label(comparison, "fork_0") != "INCOMPARABLE: frontend");
	// uptime band for draw under the quirk.
	other[3].frontend = "cli";
	for (rb::RunData& run : other) {
		run.quirks = {"draw-bimodal-by-uptime"};
		run.uptimeUs = 120000000;
	}
	other[3].uptimeUs = 5400000000LL;
	comparison = fixture.Compare({&other[0], &other[1]}, {&other[2], &other[3]});
	CHECK(Label(comparison, "alpha") == "INCOMPARABLE: uptime_band");

	// V1: info class and UNTRUSTED.
	std::vector<rb::RunData> classes = {fixture.runs[0], fixture.runs[1], fixture.runs[2],
		fixture.runs[3]};
	for (rb::RunData& run : classes) {
		for (rb::ResultRow& row : run.rows) {
			if (row.bench == "fork_0")
				row.klass = "info";
			if (row.bench == "7z_mt1")
				row.flags.push_back("UNTRUSTED:arm64-cputime-as-system");
		}
	}
	comparison = fixture.Compare({&classes[0], &classes[1]}, {&classes[2], &classes[3]});
	CHECK(Label(comparison, "fork_0") == "info" && Label(comparison, "7z_mt1") == "untrusted");

	// V7: ENV, CLOCK, GATE_FAILED.
	std::vector<rb::RunData> v7 = {fixture.runs[0], fixture.runs[1], fixture.runs[2],
		fixture.runs[3]};
	v7[0].runFlags.push_back("ENV_UNDECLARED");
	comparison = fixture.Compare({&v7[0], &v7[1]}, {&v7[2], &v7[3]});
	CHECK(Label(comparison, "fork_0") == "ENV");
	v7[0].runFlags = {};
	for (rb::RunData& run : v7) {
		run.clockChecked = false;
		run.runFlags = {"CLOCK_UNCHECKED"};
	}
	// Without the calibration (whose runs were NTP-checked) no checked run is known.
	comparison = fixture.Compare({&v7[0], &v7[1]}, {&v7[2], &v7[3]}, false);
	CHECK(Label(comparison, "fork_0") == "CLOCK");				// no checked run on this machine
	comparison = fixture.Compare({&v7[0], &v7[1]}, {&v7[2], &v7[3]});
	CHECK(Label(comparison, "fork_0") == "IMPROVEMENT");		// the calibration's runs were checked
	v7[1].clockChecked = true;
	v7[1].runFlags = {};
	comparison = fixture.Compare({&v7[0], &v7[1]}, {&v7[2], &v7[3]});
	CHECK(Label(comparison, "fork_0") == "IMPROVEMENT");		// SPEC §6.2: does not block
	comparison = fixture.Compare({&v7[0], &v7[1]}, {&v7[2], &v7[3]}, true, true);
	CHECK(Label(comparison, "fork_0") == "CLOCK");				// timekeeping patch
	v7[1].runFlags = {"CLOCK_SKEW"};
	comparison = fixture.Compare({&v7[0], &v7[1]}, {&v7[2], &v7[3]});
	CHECK(Label(comparison, "fork_0") == "CLOCK");
	std::vector<rb::RunData> gated = {fixture.runs[0], fixture.runs[1], fixture.runs[2],
		fixture.runs[3]};
	rb::SuiteSpec drawSpec;
	drawSpec.name = "draw";
	rb::BenchSpec exact;
	exact.id = "exact_test";
	exact.gate = true;
	drawSpec.benches.push_back(exact);
	for (rb::RunData& run : gated) {
		run.rows.erase(std::remove_if(run.rows.begin(), run.rows.end(),
			[](const rb::ResultRow& row) { return row.HasFlag("THROTTLE_SUSPECT"); }),
			run.rows.end());
	}
	AddRows(&gated[2], "draw", "exact_test", "pass", "higher", {0}, "info");
	AddRows(&gated[2], "draw", "alpha", "overlay/FillRect", "lower", {2000, 2001, 2002});
	AddRows(&gated[3], "draw", "alpha", "overlay/FillRect", "lower", {2000, 2001, 2002});
	std::vector<rb::SuiteSpec> specs = {drawSpec};
	rb::CompareOptions options;
	options.calibDir = fixture.calibDir;
	options.suites = &specs;
	comparison = rb::Compare({&gated[0], &gated[1]}, {&gated[2], &gated[3]}, options);
	CHECK(Label(comparison, "alpha") == "GATE_FAILED");

	// SPEC §8.5: vm-emulated -> no timing verdicts; vm-hw -> 5 % floor, 3 blocks, VM: labels.
	std::vector<rb::RunData> vm = {fixture.runs[0], fixture.runs[1], fixture.runs[2],
		fixture.runs[3]};
	for (rb::RunData& run : vm)
		run.env = "vm-emulated";
	comparison = fixture.Compare({&vm[0], &vm[1]}, {&vm[2], &vm[3]}, false);
	CHECK(Label(comparison, "fork_0") == "VM-EMULATED");
	for (rb::RunData& run : vm)
		run.env = "vm-hw";
	comparison = fixture.Compare({&vm[0], &vm[1]}, {&vm[2], &vm[3]}, false);
	CHECK(Label(comparison, "fork_0") == "blocks<3");
	std::string text = rb::FormatComparison(comparison, true);
	CHECK(text.find("VM result") != std::string::npos
		&& text.find("HOST_CONDITIONS_UNKNOWN") != std::string::npos);
}


void
TestCalibration()
{
	VerdictFixture fixture;
	rb::Calibration calibration;
	std::string error;
	std::vector<std::pair<const rb::RunData*, const rb::RunData*>> pairs = {
		{&fixture.runs[4], &fixture.runs[5]}, {&fixture.runs[6], &fixture.runs[7]}};
	CHECK(rb::Calibrate(pairs, "kernel", &calibration, &error));
	CHECK(calibration.pairs == 2 && calibration.eligible == 3 && calibration.aaFlagged == 0);
	const rb::CalibrationMetric* fork = calibration.Find("fork_0", "us_per_fork");
	CHECK(fork != nullptr && fork->pairs == 2 && Near(fork->floor, 1.5 * fork->maxGain));
	rb::Calibration parsed;
	CHECK(rb::ParseCalibration(rb::FormatCalibration(calibration), &parsed));
	CHECK(parsed.fingerprint == calibration.fingerprint && parsed.metrics.size() == 3
		&& parsed.suiteKit == "kit-kernel" && parsed.tier == "quick" && parsed.pairs == 2);
	CHECK(parsed.Find("fork_0", "us_per_fork") != nullptr
		&& Near(parsed.Find("fork_0", "us_per_fork")->floor, fork->floor));

	// Not an A/A pair: identities differ.
	CHECK(!rb::Calibrate({{&fixture.runs[0], &fixture.runs[2]}}, "kernel", &calibration, &error)
		&& error.find("CONFOUNDED") != std::string::npos);

	// A/A spread > 10 % demotes the metric to info on that machine.
	rb::RunData x = Synthetic("x", "k"), y = Synthetic("y", "k");
	AddRows(&x, "kernel", "fork_0", "us_per_fork", "lower", {800, 900, 1000});
	AddRows(&y, "kernel", "fork_0", "us_per_fork", "lower", {800, 900, 1000});
	CHECK(rb::Calibrate({{&x, &y}, {&x, &y}}, "kernel", &calibration, &error));
	CHECK(calibration.metrics.size() == 1 && calibration.metrics[0].demoted);

	// A calibration floor above the gain gives ~ (V4 with calib_floor).
	rb::Calibration wide = calibration;
	wide.metrics[0].demoted = false;
	wide.metrics[0].floor = 0.5;
	wide.suiteKit = "kit-kernel";
	std::string dir = fixture.calibDir + "/" + rb::FingerprintId(fixture.runs[0]);
	rb::WriteFile(dir + "/kernel", rb::FormatCalibration(wide));
	rb::Comparison comparison = fixture.Compare();
	CHECK(Label(comparison, "fork_0") == "~");
	CHECK(Label(comparison, "syscall_time") == "uncalibrated");	// not in that calibration
	wide.metrics[0].demoted = true;
	rb::WriteFile(dir + "/kernel", rb::FormatCalibration(wide));
	comparison = fixture.Compare();
	CHECK(Label(comparison, "fork_0") == "info (A/A spread)");
	// Calibration for another suite_kit, or with one pair, does not apply.
	wide.metrics[0].demoted = false;
	wide.suiteKit = "kit-other";
	rb::WriteFile(dir + "/kernel", rb::FormatCalibration(wide));
	CHECK(Label(fixture.Compare(), "fork_0") == "uncalibrated");
	wide.suiteKit = "kit-kernel";
	wide.pairs = 1;
	rb::WriteFile(dir + "/kernel", rb::FormatCalibration(wide));
	CHECK(Label(fixture.Compare(), "fork_0") == "uncalibrated");
}


/**
 * @brief The acceptance case: a +10 % shift on stable metrics, 3 reps x 2 blocks per
 *        side, with calibration, is detected; a 0.3 % shift is not.
 */
void
TestDetectsRealChange()
{
	auto noise = [](int i) { return 1.0 + 0.002 * ((i * 7) % 5 - 2) / 2; };	// +-0.2 %
	auto block = [&](rb::RunData* run, int seed, double shiftLower, double shiftHigher,
			double shiftSmall) {
		std::vector<double> lower, higher, small;
		for (int i = 0; i < 3; i++) {
			lower.push_back(0.589 * noise(seed + i) * shiftLower);
			higher.push_back(4151 * noise(seed + 3 + i) * shiftHigher);
			small.push_back(2087 * noise(seed + 6 + i) * shiftSmall);
		}
		AddRows(run, "kernel", "syscall_time", "us_per_syscall", "lower", lower);
		AddRows(run, "cpu", "7z_mt1", "compress_mips", "higher", higher);
		AddRows(run, "kernel", "exec", "us_per_exec", "lower", small);
	};
	std::vector<rb::RunData> runs;
	for (int i = 0; i < 4; i++)	// A/A calibration runs, two pairs
		runs.push_back(Synthetic("aa" + std::to_string(i), "base"));
	for (int i = 0; i < 4; i++)
		block(&runs[i], i * 3, 1, 1, 1);
	runs.push_back(Synthetic("A1", "base"));
	runs.push_back(Synthetic("A2", "base"));
	runs.push_back(Synthetic("B1", "patched"));
	runs.push_back(Synthetic("B2", "patched"));
	block(&runs[4], 1, 1, 1, 1);
	block(&runs[5], 2, 1, 1, 1);
	block(&runs[6], 3, 0.90, 0.90, 1.003);	// 10 % faster syscalls, 10 % fewer MIPS
	block(&runs[7], 4, 0.90, 0.90, 1.003);

	std::string calibDir = TempDir();
	for (const char* suite : {"kernel", "cpu"}) {
		rb::Calibration calibration;
		std::string error;
		CHECK(rb::Calibrate({{&runs[0], &runs[1]}, {&runs[2], &runs[3]}}, suite, &calibration,
			&error));
		rb::MakeDirectories(calibDir + "/" + calibration.fingerprint);
		rb::WriteFile(calibDir + "/" + calibration.fingerprint + "/" + suite,
			rb::FormatCalibration(calibration));
	}
	rb::CompareOptions options;
	options.calibDir = calibDir;
	rb::Comparison comparison = rb::Compare({&runs[4], &runs[5]}, {&runs[6], &runs[7]}, options);
	CHECK(Label(comparison, "syscall_time") == "IMPROVEMENT");
	CHECK(Label(comparison, "7z_mt1") == "REGRESSION");
	CHECK(Label(comparison, "exec") == "~");
	const rb::MetricResult* syscall = FindMetric(comparison, "syscall_time");
	CHECK(syscall != nullptr && Near(syscall->gain, 0.10, 0.01));
	std::string markdown = rb::FormatComparison(comparison, true);
	CHECK(markdown.find("| bench | metric | base | cand | gain | verdict |") != std::string::npos);
	CHECK(markdown.find("IMPROVEMENT") != std::string::npos
		&& markdown.find("### How to reproduce") != std::string::npos);
	rb::RemoveTree(calibDir);
}


// ---- schema 1 import and the SPEC §8.2 acceptance test ----

const char* kLegacyPairs[4][2] = {
	{"20261216T160928Z-16a-A1-quick", "20261216T162841Z-16a-A2-quick"},
	{"20261216T161907Z-16a-B1-quick", "20261216T164734Z-16a-B2-quick"},
	{"20261214T145948Z-2741-A1", "20261214T153143Z-2741-A2"},
	{"20261214T151725Z-2748-B1", "20261214T154604Z-2748-B2"},
};


/** @brief compare.py's tally (all groups, all metrics) for one A/A pair. */
int
OldRuleVerdicts(const rb::RunData& base, const rb::RunData& candidate)
{
	std::vector<std::tuple<std::string, std::string, std::string>> keys;
	for (const rb::RunData* run : {&base, &candidate}) {
		for (const rb::ResultRow& row : run->rows) {
			auto key = std::make_tuple(row.suite, row.bench, row.metric);
			if (row.hasValue && !row.HasFlag("CONTAMINATED")
				&& std::find(keys.begin(), keys.end(), key) == keys.end())
				keys.push_back(key);
		}
	}
	int verdicts = 0;
	for (const auto& key : keys) {
		std::vector<double> x, y;
		std::string better;
		for (const rb::ResultRow& row : base.rows) {
			if (std::make_tuple(row.suite, row.bench, row.metric) == key && row.hasValue
				&& !row.HasFlag("CONTAMINATED")) {
				x.push_back(row.value);
				better = row.better;
			}
		}
		for (const rb::ResultRow& row : candidate.rows) {
			if (std::make_tuple(row.suite, row.bench, row.metric) == key && row.hasValue
				&& !row.HasFlag("CONTAMINATED"))
				y.push_back(row.value);
		}
		if (x.empty() || y.empty())
			continue;
		double gain;
		std::string verdict = rb::OldRuleVerdict(rb::Summarize(x), rb::Summarize(y), better,
			false, &gain);
		verdicts += verdict == "IMPROVEMENT" || verdict == "REGRESSION" ? 1 : 0;
	}
	return verdicts;
}


void
TestLegacyAcceptance(const std::string& fixtures, const std::vector<rb::SuiteSpec>& suites)
{
	rb::LoadOptions options;
	options.legacyMachine = "pi4";
	options.legacyEnv = "bare-metal";
	options.suites = &suites;
	std::string dir = fixtures + "/legacy";
	const int expectedOld[4] = {10, 16, 10, 15};	// SPEC §8.2

	for (int i = 0; i < 4; i++) {
		rb::RunData base, candidate;
		std::string error;
		bool ok = rb::LoadRun(dir + "/" + kLegacyPairs[i][0], options, &base, &error)
			&& rb::LoadRun(dir + "/" + kLegacyPairs[i][1], options, &candidate, &error);
		CHECK(ok);
		if (!ok) {
			fprintf(stderr, "  %s\n", error.c_str());
			continue;
		}
		CHECK(base.schema == 1 && base.tier == "quick" && base.arch == "arm64"
			&& base.cpuCount == "4" && base.machine == "pi4" && base.env == "bare-metal");
		CHECK(base.rows.size() == 413 && base.identity.size() == 5);
		CHECK(base.suiteKit["kernel"] == "c38a0c9f4892");	// the pre-fix arm64 kernel kit

		// compare.py's rule, ported, reproduces SPEC §8.2's false verdicts.
		int old = OldRuleVerdicts(base, candidate);
		CHECK(old == expectedOld[i]);
		if (old != expectedOld[i])
			fprintf(stderr, "  pair %d: old rule gave %d, SPEC says %d\n", i, old, expectedOld[i]);

		// renkubench: no verdict at all.
		rb::CompareOptions compareOptions;
		compareOptions.suites = &suites;
		rb::Comparison comparison = rb::Compare({&base}, {&candidate}, compareOptions);
		int verdicts = 0;
		for (const auto& entry : comparison.labels) {
			if (entry.first.find("IMPROVEMENT") != std::string::npos
				|| entry.first.find("REGRESSION") != std::string::npos)
				verdicts += entry.second;
		}
		CHECK(verdicts == 0);
		CHECK(comparison.identity == "NO_CHANGE");
	}

	// With an A/A calibration from the 16a pairs, A1 vs A2 still gives no verdict.
	rb::RunData runs[4];
	std::string error;
	for (int i = 0; i < 4; i++)
		CHECK(rb::LoadRun(dir + "/" + kLegacyPairs[i / 2][i % 2], options, &runs[i], &error));
	std::string calibDir = TempDir();
	int calibrated = 0;
	for (const char* suite : {"kernel", "cpu", "draw"}) {
		rb::Calibration calibration;
		if (!rb::Calibrate({{&runs[0], &runs[1]}, {&runs[2], &runs[3]}}, suite, &calibration,
				&error))
			continue;
		calibrated++;
		rb::MakeDirectories(calibDir + "/" + calibration.fingerprint);
		rb::WriteFile(calibDir + "/" + calibration.fingerprint + "/" + suite,
			rb::FormatCalibration(calibration));
	}
	CHECK(calibrated == 3);
	rb::CompareOptions compareOptions;
	compareOptions.suites = &suites;
	compareOptions.calibDir = calibDir;
	rb::Comparison comparison = rb::Compare({&runs[0]}, {&runs[1]}, compareOptions);
	CHECK(comparison.labels.count("IMPROVEMENT") == 0 && comparison.labels.count("REGRESSION") == 0);
	rb::RemoveTree(calibDir);

	// The importer fixes the harness's suite versions (not the current manifests).
	CHECK(runs[0].suiteVersion["kernel"] == 1 && runs[0].suiteVersion["cpu"] == 1
		&& runs[0].suiteVersion["draw"] == 1 && runs[0].suiteVersion["compile"] == 1);
	CHECK(rb::HarnessSuiteVersion("compile") == 1 && rb::HarnessSuiteVersion("boot") == 0);
	int compileVersion = 0;
	for (const rb::SuiteSpec& suite : suites) {
		if (suite.name == "compile")
			compileVersion = suite.version;
	}
	CHECK(compileVersion == 2);

	// A renkubench run of the fixed kit against a harness run: kernel INCOMPARABLE
	// (suite_kit), cpu comparable as before, draw INCOMPARABLE (frontend), and
	// compile INCOMPARABLE (suite_version: harness v1 vs manifest v2).
	rb::RunData harness = runs[0];
	rb::RunData current = runs[0];
	current.schema = 2;
	current.frontend = "cli";
	current.suiteKit["kernel"] = "12481c217da3";
	for (const rb::SuiteSpec& suite : suites)
		current.suiteVersion[suite.name] = suite.version;
	for (rb::RunData* run : {&harness, &current}) {
		for (int rep = 1; rep <= 3; rep++) {
			rb::ResultRow row;
			row.suite = "compile";
			row.bench = "cc_sqlite";
			row.metric = "wall_s";
			row.better = "lower";
			row.klass = "verdict";
			row.hasValue = true;
			row.value = 147 + rep;
			row.rep = rep;
			run->rows.push_back(row);
		}
	}
	comparison = rb::Compare({&harness}, {&current}, compareOptions);
	int checkedSuites = 0;
	for (const rb::SuiteResult& suite : comparison.suites) {
		if (suite.name == "kernel")
			CHECK(suite.refusal == "INCOMPARABLE: suite_kit");
		if (suite.name == "cpu")
			CHECK(suite.refusal.compare(0, 12, "INCOMPARABLE") != 0);
		if (suite.name == "draw")
			CHECK(suite.refusal == "INCOMPARABLE: frontend");
		if (suite.name == "compile")
			CHECK(suite.refusal == "INCOMPARABLE: suite_version");
		checkedSuites++;
	}
	CHECK(checkedSuites == 4);
}


// ---- the commands on run directories ----

/** @brief Writes a minimal schema-2 run directory. */
void
WriteRun(const std::string& root, const std::string& id, const std::string& campaign,
	const std::string& side, int block, const std::string& kernelHash, double value)
{
	std::string dir = root + "/runs/" + id;
	rb::MakeDirectories(dir);
	std::string json = "{\"schema\":1,\"run\":\"" + id + "\",\"label\":\"t\",\"tier\":\"quick\","
		"\"frontend\":\"cli\",\"app_version\":\"test\",\"campaign\":"
		+ (campaign.empty() ? std::string("null") : "\"" + campaign + "\"") + ",\"side\":"
		+ (side.empty() ? std::string("null") : "\"" + side + "\"") + ",\"block\":"
		+ std::to_string(block) + ",\"machine\":\"m\",\"arch\":\"arm64\",\"env\":\"bare-metal\","
		"\"kit_id\":\"k\",\"helpers\":{\"rb_sentinel\":\"s\"},\"suites\":[{\"name\":\"kernel\","
		"\"version\":1,\"suite_kit\":\"kk\"}],\"flags\":[],\"clock\":{\"status\":\"ntp-checked\"},"
		"\"quirks\":[],\"uptime_us_at_start\":1,\"done\":\"OK\",\"detect\":{\"cpu.model\":\"u\","
		"\"cpu.count\":\"4\",\"ram.mib\":\"1\",\"os.version\":\"hrev1\",\"env.hypervisor\":\"\","
		"\"settings.acceleration\":\"\",\"identity./boot/system/kernel_arm64\":\"" + kernelHash
		+ "\"}}\n";
	rb::WriteFile(dir + "/run.json", json);
	std::string rows;
	for (int rep = 1; rep <= 3; rep++) {
		char row[400];
		snprintf(row, sizeof(row), "{\"schema\":2,\"run\":\"%s\",\"suite\":\"kernel\","
			"\"bench\":\"fork_0\",\"metric\":\"us_per_fork\",\"value\":%g,\"unit\":\"us\","
			"\"better\":\"lower\",\"class\":\"verdict\",\"rep\":%d,\"attempt\":1,\"flags\":[]}\n",
			id.c_str(), value + rep, rep);
		rows += row;
	}
	rb::WriteFile(dir + "/results.jsonl", rows);
}


void
TestCommands(const std::vector<rb::SuiteSpec>& suites)
{
	std::string root = TempDir();
	WriteRun(root, "r1", "camp", "A", 1, "base", 800);
	WriteRun(root, "r2", "camp", "B", 1, "cand", 700);
	WriteRun(root, "r3", "camp", "B", 2, "cand", 702);
	WriteRun(root, "r4", "camp", "A", 2, "base", 801);
	WriteRun(root, "aa1", "", "", 0, "base", 800);
	WriteRun(root, "aa2", "", "", 0, "base", 800.5);
	WriteRun(root, "aa3", "", "", 0, "base", 801);
	WriteRun(root, "aa4", "", "", 0, "base", 800.2);
	std::string outPath = root + "/out.txt";
	auto run = [&](int (*command)(const std::vector<std::string>&, const rb::CommandContext&),
			std::vector<std::string> args) {
		rb::CommandContext context;
		context.runRoot = root;
		context.suites = suites;
		FILE* out = fopen(outPath.c_str(), "w");
		context.out = out;
		context.err = out;
		int result = command(args, context);
		fclose(out);
		return result;
	};
	auto output = [&]() {
		std::string text;
		rb::ReadFile(outPath, &text);
		return text;
	};

	CHECK(run(rb::CompareCommand, {"r1"}) == 0 && output().find("us_per_fork") != std::string::npos);
	CHECK(run(rb::CompareCommand, {"r1", "r2"}) == 0 && output().find("blocks<2") != std::string::npos);
	CHECK(run(rb::CompareCommand, {"--md", "r1", "r4", "--vs", "r2", "r3"}) == 0);
	CHECK(output().find("uncalibrated") != std::string::npos
		&& output().find("### Summary") != std::string::npos);
	CHECK(run(rb::CompareCommand, {"r1", "r2", "aa1"}) == 2);	// aa1 has no side
	CHECK(run(rb::CompareCommand, {"--bogus", "r1"}) == 2);
	CHECK(run(rb::CompareCommand, {"nosuchrun"}) == 1);

	CHECK(run(rb::CalibrateCommand, {"aa1", "aa2", "aa3"}) == 2);	// odd count
	CHECK(run(rb::CalibrateCommand, {"aa1", "aa2", "aa3", "aa4"}) == 0);
	CHECK(output().find("kernel: 2 A/A pair(s)") != std::string::npos);
	CHECK(run(rb::CalibrateCommand, {"r1", "r2"}) == 1);	// not an A/A pair
	CHECK(output().find("CONFOUNDED") != std::string::npos);

	CHECK(run(rb::ReportCommand, {"camp"}) == 0);
	std::string text = output();
	CHECK(text.find("IMPROVEMENT") != std::string::npos);
	std::string report;
	CHECK(rb::ReadFile(root + "/campaigns/camp/report.md", &report)
		&& report.find("IMPROVEMENT") != std::string::npos
		&& report.find("Base (A): 2 run(s): r1, r4") != std::string::npos);
	CHECK(rb::ReadFile(root + "/campaigns/camp/compare.txt", &report));
	CHECK(run(rb::ReportCommand, {"nosuchcampaign"}) == 1);
	rb::RemoveTree(root);
}

void
TestDataOnlySuiteRefused(const std::vector<rb::SuiteSpec>& suites)
{
	// A manifest with `runnable no` is data for compare only.
	std::vector<rb::SuiteSpec> dataOnly = suites;
	for (rb::SuiteSpec& suite : dataOnly)
		suite.runnable = suite.name != "cpu";
	std::string root = TempDir();
	rb::MakeDirectories(root + "/kit");
	rb::WriteFile(root + "/kit/kit.sha256", "1  rb_sentinel\n");
	rb::Platform platform;
	rb::RunContext context;
	context.platform = &platform;
	context.settings = rb::Settings::FromMap({{"machine_name", "m"},
		{"run_root", root + "/root"}, {"lock", root + "/bench.lock"}});
	context.kitDir = root + "/kit";
	context.suites = dataOnly;
	std::string outPath = root + "/out.txt";
	FILE* out = fopen(outPath.c_str(), "w");
	context.out = out;
	context.err = out;
	rb::RunRequest request;
	request.suites = {"cpu"};
	request.tier = "quick";
	request.label = "x";
	int result = rb::ExecuteRun(request, context);
	fclose(out);
	std::string text;
	rb::ReadFile(outPath, &text);
	CHECK(result == rb::kExitRefused && text.find("not run yet") != std::string::npos);
	struct stat info;
	CHECK(stat((root + "/bench.lock").c_str(), &info) != 0);
	rb::RemoveTree(root);
}

}	// namespace


void
RunStage3Tests(const std::string& fixtures)
{
	TestParsers(fixtures);
	TestJson();
	std::vector<rb::SuiteSpec> suites;
	CHECK(LoadManifests(fixtures, &suites));
	TestManifests(fixtures, suites);
	TestOldRule();
	TestVerdicts();
	TestCalibration();
	TestDetectsRealChange();
	TestLegacyAcceptance(fixtures, suites);
	TestCommands(suites);
	TestDataOnlySuiteRefused(suites);
}
