/**
 * @file test_stage4.cpp
 * @brief Unit tests: SNTP packets and clock ratio (SPEC §6.2), overlay probe
 *        evaluation (§7.2), plan capabilities/processes/parallel (§4.3, §5.1),
 *        wall measurements, ledger compatibility, and §6.2(b) in comparisons.
 *        Whole-run tests of these features are in test_stage2.cpp.
 */
#include "Compare.h"
#include "FileUtil.h"
#include "Manifest.h"
#include "Ntp.h"
#include "Overlay.h"
#include "Parsers.h"
#include "Plan.h"
#include "Results.h"

#include "TestCheck.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unistd.h>

namespace {

void
PutTimestamp(uint8_t* bytes, uint64_t value)
{
	for (int i = 7; i >= 0; i--) {
		bytes[i] = static_cast<uint8_t>(value & 0xff);
		value >>= 8;
	}
}


void
TestNtpPackets()
{
	// 1970-01-01 is 2208988800 s after the NTP epoch.
	const uint64_t unixEpoch = 2208988800ULL << 32;
	CHECK(rb::NtpTimestampToUs(unixEpoch) == 2208988800LL * 1000000);
	CHECK(rb::NtpTimestampToUs(unixEpoch | 0x80000000ULL) == 2208988800LL * 1000000 + 500000);
	CHECK(rb::UsToNtpTimestamp(2208988800LL * 1000000 + 250000) == (unixEpoch | 0x40000000ULL));
	int64_t us = 3900000123456789LL;
	CHECK(std::llabs(rb::NtpTimestampToUs(rb::UsToNtpTimestamp(us)) - us) <= 1);

	uint8_t request[rb::kNtpPacketSize];
	rb::BuildNtpRequest(request, 0x0102030405060708ULL);
	CHECK(request[0] == 0x23);			// LI 0, VN 4, mode 3
	CHECK(request[40] == 0x01 && request[47] == 0x08);
	bool rest = true;
	for (int i = 1; i < 40; i++)
		rest = rest && request[i] == 0;
	CHECK(rest);

	uint64_t nonce = 0x1122334455667788ULL;
	uint8_t reply[rb::kNtpPacketSize];
	memset(reply, 0, sizeof(reply));
	reply[0] = (0 << 6) | (4 << 3) | 4;	// server
	reply[1] = 2;						// stratum
	PutTimestamp(reply + 24, nonce);	// originate = our transmit
	PutTimestamp(reply + 32, rb::UsToNtpTimestamp(us));			// T2
	PutTimestamp(reply + 40, rb::UsToNtpTimestamp(us + 300));	// T3
	rb::NtpServerTimes times;
	std::string error;
	CHECK(rb::ParseNtpResponse(reply, sizeof(reply), nonce, &times, &error));
	CHECK(std::llabs(times.receiveUs - us) <= 1 && std::llabs(times.transmitUs - us - 300) <= 1
		&& times.stratum == 2);

	CHECK(!rb::ParseNtpResponse(reply, 47, nonce, &times, &error) && error == "short reply");
	CHECK(!rb::ParseNtpResponse(reply, sizeof(reply), nonce + 1, &times, &error)
		&& error.find("originate") != std::string::npos);
	uint8_t bad[rb::kNtpPacketSize];
	memcpy(bad, reply, sizeof(bad));
	bad[1] = 0;		// kiss-o'-death
	CHECK(!rb::ParseNtpResponse(bad, sizeof(bad), nonce, &times, &error));
	memcpy(bad, reply, sizeof(bad));
	bad[0] = (3 << 6) | (4 << 3) | 4;	// unsynchronized
	CHECK(!rb::ParseNtpResponse(bad, sizeof(bad), nonce, &times, &error));
	memcpy(bad, reply, sizeof(bad));
	bad[0] = (4 << 3) | 3;	// client mode
	CHECK(!rb::ParseNtpResponse(bad, sizeof(bad), nonce, &times, &error));
}


void
TestClockRatio()
{
	// Exchange at local 1000..1200 us; server spent 100 us between T2 and T3.
	rb::NtpServerTimes server;
	server.receiveUs = 5000000;
	server.transmitUs = 5000100;
	rb::NtpPoint start = rb::MakeNtpPoint(1000, 1200, server);
	CHECK(start.localUs == 1100 && start.serverUs == 5000050 && start.delayUs == 100);

	// 300 s later locally, 300 s later at the server: ratio 1.
	server.receiveUs += 300000000;
	server.transmitUs += 300000000;
	rb::NtpPoint end = rb::MakeNtpPoint(300001000, 300001200, server);
	CHECK(std::fabs(rb::ClockRatio(start, end) - 1.0) < 1e-12);
	// system_time() running 1 % slow: the server sees 1 % more time.
	server.receiveUs = 5000000 + 303000000;
	server.transmitUs = server.receiveUs + 100;
	end = rb::MakeNtpPoint(300001000, 300001200, server);
	double ratio = rb::ClockRatio(start, end);
	CHECK(std::fabs(ratio - 1.01) < 1e-6 && std::fabs(ratio - 1) > rb::kClockSkewLimit);
	// 0.1 % stays inside the limit.
	server.receiveUs = 5000000 + 300300000;
	server.transmitUs = server.receiveUs + 100;
	end = rb::MakeNtpPoint(300001000, 300001200, server);
	CHECK(std::fabs(rb::ClockRatio(start, end) - 1) < rb::kClockSkewLimit);
	CHECK(rb::ClockRatio(end, start) == 0);	// end not after start
}


void
TestOverlayUnits()
{
	CHECK(rb::OverlayLibraryPath("/o", nullptr) == std::string("/o:") + rb::DefaultLibraryPath());
	CHECK(rb::OverlayLibraryPath("/o", "/x:/y") == "/o:/x:/y");

	std::map<std::string, std::string> mapped = rb::ParseProbeOutput(
		"load libbe.so ok\nimage /boot/system/runtime_loader\nimage /o/libroot.so\n"
		"image /boot/system/lib/libbe.so\nimage /boot/system/lib/libroot.so\n");
	CHECK(mapped.size() == 3 && mapped["libroot.so"] == "/o/libroot.so");	// first one wins
	CHECK(mapped["libbe.so"] == "/boot/system/lib/libbe.so");

	auto identity = [](const std::string& path) { return path; };
	rb::OverlayCheck check = rb::EvaluateProbe({"libroot.so"}, mapped, "/o", "B",
		+identity);
	CHECK(check.applied && check.libraries.size() == 1 && check.libraries[0].fromOverlay);
	check = rb::EvaluateProbe({"libroot.so", "libbe.so"}, mapped, "/o", "B", +identity);
	CHECK(!check.applied && check.problem.find("libbe.so came from") != std::string::npos);
	check = rb::EvaluateProbe({"libroot.so"}, mapped, "/o", "A", +identity);
	CHECK(!check.applied && check.problem.find("side A") != std::string::npos);
	check = rb::EvaluateProbe({"libbe.so"}, mapped, "/o", "A", +identity);
	CHECK(check.applied);
	check = rb::EvaluateProbe({"libmissing.so"}, mapped, "/o", "B", +identity);
	CHECK(!check.applied && check.problem.find("not mapped") != std::string::npos);
	check = rb::EvaluateProbe({}, mapped, "/o", "B", +identity);
	CHECK(!check.applied);
	// "/o2/..." is not inside "/o".
	check = rb::EvaluateProbe({"libx.so"}, {{"libx.so", "/o2/libx.so"}}, "/o", "B", +identity);
	CHECK(!check.applied);

	char dir[] = "/tmp/rb_stage4_XXXXXX";
	CHECK(mkdtemp(dir) != nullptr);
	rb::WriteFile(std::string(dir) + "/libbe.so", "x");
	rb::WriteFile(std::string(dir) + "/libroot.so.1", "x");
	rb::WriteFile(std::string(dir) + "/notes.txt", "x");
	std::vector<std::string> names = rb::OverlayLibraryNames(dir);
	CHECK(names.size() == 2 && names[0] == "libbe.so" && names[1] == "libroot.so.1");
	rb::RemoveTree(dir);
}


void
TestPlanStage4()
{
	rb::SuiteSpec suite;
	suite.name = "s";
	suite.version = 1;
	rb::BenchSpec par;
	par.id = "par";
	par.parser = "wall";
	par.parallel = 0;
	par.tiers["quick"] = {1, "gcc -c {tmp}/x{i}.c"};
	rb::BenchSpec three;
	three.id = "three";
	three.parser = "alpha";
	three.processes = 3;
	three.tiers["quick"] = {1, "{kit}/a"};
	rb::BenchSpec zip;
	zip.id = "zip";
	zip.parser = "7z";
	zip.requiredCaps = {"7z"};
	zip.tiers["quick"] = {1, "7z b"};
	suite.benches = {par, three, zip};
	rb::PlanOptions options;
	options.tier = "quick";
	options.kitDir = "/k";
	options.tmpDir = "/t";
	options.cpuCount = 4;
	options.resolveProgram = [](const std::string& name) {
		return name == "gcc" ? std::string("/bin/gcc") : std::string();
	};
	options.hasCapability = [](const std::string& name) { return name != "7z"; };
	std::vector<rb::Step> steps;
	std::string error;
	CHECK(rb::BuildPlan({suite}, options, &steps, &error));
	const rb::Step* parStep = nullptr;
	const rb::Step* threeStep = nullptr;
	const rb::Step* zipStep = nullptr;
	for (const rb::Step& step : steps) {
		if (step.bench == "par")
			parStep = &step;
		if (step.bench == "three")
			threeStep = &step;
		if (step.bench == "zip")
			zipStep = &step;
	}
	CHECK(parStep && parStep->parallel == 4 && parStep->argv[0] == "/bin/gcc"
		&& parStep->argv[2] == "/t/x{i}.c");	// {i} is left for the runner
	CHECK(threeStep && threeStep->processes == 3 && threeStep->parallel == 1);
	CHECK(zipStep && zipStep->kind == rb::StepKind::kSkip && zipStep->reason == "no-cap:7z");

	// Suite-level requirement missing: only skip steps, no sentinel or idle for it.
	suite.requiredCaps = {"desktop"};
	options.hasCapability = [](const std::string& name) { return name != "desktop"; };
	CHECK(rb::BuildPlan({suite}, options, &steps, &error));
	int skips = 0, idles = 0, sentinels = 0;
	for (const rb::Step& step : steps) {
		skips += step.kind == rb::StepKind::kSkip && step.reason == "no-cap:desktop" ? 1 : 0;
		idles += step.kind == rb::StepKind::kIdleCheck ? 1 : 0;
		sentinels += step.kind == rb::StepKind::kSentinel ? 1 : 0;
	}
	CHECK(skips == 3 && idles == 0 && sentinels == 1);	// only the closing sentinel

	// Manifest field parallel.
	rb::SettingsNode root;
	auto node = [](const std::string& name, std::vector<std::string> values,
			std::vector<rb::SettingsNode> children = {}) {
		rb::SettingsNode n;
		n.name = name;
		n.values = values;
		n.children = children;
		return n;
	};
	auto tier = node("quick", {}, {node("reps", {"1"}), node("command", {"x"})});
	root.children = {node("name", {"m"}), node("version", {"1"}),
		node("bench", {"a"}, {node("parser", {"wall"}), node("parallel", {"ncpu"}), tier}),
		node("bench", {"b"}, {node("parser", {"wall"}), node("parallel", {"3"}), tier})};
	rb::SuiteSpec parsed;
	CHECK(rb::SuiteFromTree(root, &parsed, &error) && parsed.benches[0].parallel == 0
		&& parsed.benches[1].parallel == 3);
	root.children[2].children[1] = node("parallel", {"many"});
	CHECK(!rb::SuiteFromTree(root, &parsed, &error));
}


void
TestWallAndLedger()
{
	std::vector<rb::Measurement> rows = rb::WallMeasurements(148500000, 140000000, 5000000);
	CHECK(rows.size() == 3 && rows[0].metric == "wall_s" && rows[0].value == 148.5
		&& rows[1].metric == "user_s" && rows[1].value == 140 && rows[2].value == 5);
	CHECK(rb::HasParser("wall") && rb::Parse("wall", "anything").empty());

	rb::LedgerEntry entry;
	entry.seq = 3;
	entry.kind = "bench";
	entry.userUs = 1234;
	entry.sysUs = 56;
	rb::LedgerEntry parsed;
	CHECK(rb::ParseLedgerLine(rb::FormatLedgerLine(entry), &parsed));
	CHECK(parsed.userUs == 1234 && parsed.sysUs == 56);
	// Stage 2 ledgers (14 fields) still read, for resume.
	CHECK(rb::ParseLedgerLine("1\tbench\t-\t-\t1\t1\t1\t-\t0\t0\t0\t-\t0\t-\n", &parsed)
		&& parsed.userUs == 0);
}


void
TestCheckedMachines()
{
	auto run = [](const std::string& id, const std::string& kernel, double value) {
		rb::RunData data;
		data.id = id;
		data.machine = "m";
		data.env = "bare-metal";
		data.tier = "quick";
		data.frontend = "cli";
		data.runFlags = {"CLOCK_UNCHECKED"};
		data.identity = {{"/k", kernel}};
		data.suiteKit["kernel"] = "kk";
		data.suiteVersion["kernel"] = 1;
		for (int i = 0; i < 3; i++) {
			rb::ResultRow row;
			row.suite = "kernel";
			row.bench = "b";
			row.metric = "m";
			row.better = "lower";
			row.klass = "verdict";
			row.hasValue = true;
			row.value = value + i;
			row.flags = {"CLOCK_UNCHECKED"};
			data.rows.push_back(row);
		}
		return data;
	};
	rb::RunData a1 = run("a1", "x", 100), a2 = run("a2", "x", 100);
	rb::RunData b1 = run("b1", "y", 50), b2 = run("b2", "y", 50);
	rb::CompareOptions options;
	rb::Comparison comparison = rb::Compare({&a1, &a2}, {&b1, &b2}, options);
	CHECK(comparison.suites.size() == 1 && comparison.suites[0].refusal == "CLOCK");
	// SPEC §6.2(b): once the machine has an NTP-checked run, CLOCK_UNCHECKED no longer blocks.
	options.checkedMachines = {"m"};
	comparison = rb::Compare({&a1, &a2}, {&b1, &b2}, options);
	CHECK(comparison.suites[0].refusal.empty()
		&& comparison.suites[0].metrics[0].label == "uncalibrated");
	options.timekeeping = true;	// SPEC §6.2(a)
	comparison = rb::Compare({&a1, &a2}, {&b1, &b2}, options);
	CHECK(comparison.suites[0].refusal == "CLOCK");
	// Image and overlay runs are not comparable.
	b2.mode = "overlay";
	options.timekeeping = false;
	comparison = rb::Compare({&a1, &a2}, {&b1, &b2}, options);
	CHECK(comparison.incomparable == "INCOMPARABLE: mode");
}

void
TestDnsTimeout()
{
	std::string address, reason;
	CHECK(rb::ResolveWithTimeout([](std::string* a, std::string*) {
		*a = "192.0.2.1";
		return true;
	}, 1000000, &address, &reason) && address == "192.0.2.1");
	CHECK(!rb::ResolveWithTimeout([](std::string*, std::string* why) {
		*why = "cannot resolve x";
		return false;
	}, 1000000, &address, &reason) && reason == "cannot resolve x");
	// A resolver that hangs: the wait ends at the timeout with dns-timeout.
	struct timespec start, end;
	clock_gettime(CLOCK_MONOTONIC, &start);
	bool ok = rb::ResolveWithTimeout([](std::string* a, std::string*) {
		usleep(1500000);
		*a = "too late";
		return true;
	}, 100000, &address, &reason);
	clock_gettime(CLOCK_MONOTONIC, &end);
	double waited = (end.tv_sec - start.tv_sec) + (end.tv_nsec - start.tv_nsec) / 1e9;
	CHECK(!ok && reason.compare(0, 11, "dns-timeout") == 0);
	CHECK(waited >= 0.09 && waited < 0.8);
}

}	// namespace


void
RunStage4Tests()
{
	TestNtpPackets();
	TestClockRatio();
	TestOverlayUnits();
	TestPlanStage4();
	TestWallAndLedger();
	TestCheckedMachines();
	TestDnsTimeout();
}
