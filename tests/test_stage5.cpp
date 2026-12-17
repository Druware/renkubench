/**
 * @file test_stage5.cpp
 * @brief Unit tests: campaign files and planning (SPEC §7.1), the boot stamp
 *        line and stamp consumption, boot timeline parsing (§5.4.5), history
 *        (§9.4) and import-legacy (§11). Whole-run tests of these are in
 *        test_stage2.cpp.
 */
#include "Boot.h"
#include "Campaign.h"
#include "Commands.h"
#include "FileUtil.h"
#include "History.h"
#include "RunData.h"
#include "Settings.h"

#include "TestCheck.h"

#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

namespace rb {
bool MiniParseDriverSettings(const std::string& text, SettingsNode* root);
}

namespace {

std::string
TempDir()
{
	char path[] = "/tmp/rb_stage5_XXXXXX";
	char* made = mkdtemp(path);
	return made != nullptr ? made : "";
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
TestCampaignFile()
{
	rb::Campaign campaign;
	campaign.name = "strcmp";
	campaign.tier = "quick";
	campaign.suites = {"cpu", "kernel"};
	campaign.expect = {"libroot.so"};
	campaign.created = "2026-12-16T22:00:00Z";
	CHECK(campaign.NextSide() == "A" && campaign.NextIndex() == 0);
	campaign.runs = {{"r1", "A", 1, "ok"}, {"r2", "B", 1, "ok"}};
	CHECK(campaign.NextIndex() == 2 && campaign.NextSide() == "B");
	CHECK(rb::NextHint(campaign) == "next: side B, run 2 of 3 - boot the candidate image, then "
		"start within 10 min of boot");
	// Runs out of the planned order still fill each side's slots.
	campaign.runs.push_back({"r3", "A", 2, "ok"});
	CHECK(campaign.NextIndex() == 2 && campaign.NextSide() == "B");

	std::string text = rb::FormatCampaign(campaign);
	rb::SettingsNode root;
	CHECK(rb::MiniParseDriverSettings(text, &root));
	rb::Campaign parsed;
	std::string error;
	CHECK(rb::CampaignFromTree(root, &parsed, &error));
	CHECK(parsed.name == "strcmp" && parsed.mode == "image" && parsed.tier == "quick"
		&& parsed.suites == campaign.suites && parsed.order == "ABBAAB" && !parsed.calibration
		&& parsed.expect == campaign.expect && parsed.created == campaign.created
		&& parsed.runs.size() == 3 && parsed.runs[2].id == "r3" && parsed.runs[2].block == 2);
#ifdef __HAIKU__
	rb::SettingsNode libroot;
	CHECK(rb::ParseDriverSettingsTree(text, &libroot) && SameTree(root, libroot));
#endif

	CHECK(rb::CampaignMismatch(campaign, "image", "quick", {"kernel", "cpu"}).empty());
	CHECK(rb::CampaignMismatch(campaign, "image", "full", {"kernel", "cpu"}).find("tier")
		!= std::string::npos);
	CHECK(rb::CampaignMismatch(campaign, "image", "quick", {"kernel"}).find("suites")
		!= std::string::npos);
	CHECK(rb::CampaignMismatch(campaign, "overlay", "quick", {"kernel", "cpu"}).find("mode")
		!= std::string::npos);

	CHECK(rb::NormalizeOrder("A B b a") == "ABBA" && rb::NormalizeOrder("ABC").empty());
	campaign.runs = {{"a", "A", 1, "ok"}, {"b", "B", 1, "ok"}, {"c", "B", 2, "ok"},
		{"d", "A", 2, "ok"}, {"e", "A", 3, "ok"}, {"f", "B", 3, "ok"}};
	CHECK(campaign.NextIndex() == -1 && rb::NextHint(campaign).find("complete") == 0);
	campaign.runs.clear();
	campaign.calibration = true;
	CHECK(rb::NextHint(campaign).find("calibration") != std::string::npos);

	root.children.erase(root.children.begin());	// no name
	CHECK(!rb::CampaignFromTree(root, &parsed, &error));
}


void
TestStampLine()
{
	std::string dir = TempDir();
	std::string script = dir + "/boot/UserBootscript";
	std::string line = rb::StampLine("/k it", "/r/boot/stamp");
	CHECK(line.find(rb::StampMarker()) != std::string::npos);
	CHECK(line.find("'/k it/rb_stamp'") != std::string::npos && line.find("'/r/boot/stamp'")
		!= std::string::npos);

	// A missing script is created with a header; removing the line removes the file again.
	std::string message;
	CHECK(rb::InstallStampLine(script, line, &message) && message.find("created") != std::string::npos);
	CHECK(rb::StampLines(script).size() == 1);
	CHECK(rb::RemoveStampLine(script, &message));
	struct stat info;
	CHECK(stat(script.c_str(), &info) != 0);

	// An existing script keeps every other line, including another tool's stamp line.
	std::string original = "#!/bin/sh\n# user line\n"
		"[ -d /x ] && echo $(system_time) >> /x/stamps # RENKUOS-BENCH-STAMP (other tool)\n";
	rb::WriteFile(script, original);
	CHECK(rb::InstallStampLine(script, line, &message));
	CHECK(rb::InstallStampLine(script, line, &message) && message.find("updated") == 0);
	std::string text;
	rb::ReadFile(script, &text);
	CHECK(text == original + line + "\n");	// once, at the end
	CHECK(rb::StampLines(script).size() == 1);
	CHECK(rb::RemoveStampLine(script, &message) && message.find("removed 1") == 0);
	rb::ReadFile(script, &text);
	CHECK(text == original);
	CHECK(rb::RemoveStampLine(script, &message) && message.find("no boot stamp line") == 0);
	rb::RemoveTree(dir);
}


void
TestConsumeStamp()
{
	std::string root = TempDir();
	std::string stamp = rb::StampPath(root);
	rb::MakeDirectories(root + "/boot");
	CHECK(rb::ConsumeStamp(root, "r0", "1797000000", 9000000).status == "none");

	rb::WriteFile(stamp, "4321000 1797000000\n");
	rb::StampResult result = rb::ConsumeStamp(root, "r1", "1797000001", 9000000);
	CHECK(result.status == "consumed" && result.systemTimeUs == 4321000);
	struct stat info;
	CHECK(stat(stamp.c_str(), &info) != 0 && stat((stamp + ".used-r1").c_str(), &info) == 0);
	CHECK(rb::ConsumeStamp(root, "r2", "1797000001", 9000000).status == "none");	// once only

	rb::WriteFile(stamp, "4321000 1796000000\n");	// an earlier boot
	result = rb::ConsumeStamp(root, "r3", "1797000000", 9000000);
	CHECK(result.status == "stale" && result.reason.find("another boot") != std::string::npos);
	CHECK(stat((stamp + ".stale-r3").c_str(), &info) == 0);

	rb::WriteFile(stamp, "99000000 1797000000\n");	// later than now
	CHECK(rb::ConsumeStamp(root, "r4", "1797000000", 9000000).status == "stale");
	rb::WriteFile(stamp, "garbage\n");
	CHECK(rb::ConsumeStamp(root, "r5", "1797000000", 9000000).status == "unreadable");
	rb::RemoveTree(root);
}


void
TestBootTimeline()
{
	std::string syslog =
		"KERN: Welcome to the Haiku boot loader!\n"
		"KERN: boot_timeline: loader_entry 900000 us (+0 us)\n"
		"KERN: Welcome to kernel debugger output!\n"
		"KERN: boot_timeline: kernel_entry 1500000 us (+600000 us)\n"
		"USER: something\n"
		"KERN: Welcome to the Haiku boot loader!\n"
		"KERN: boot_timeline: loader_entry 800000 us (+0 us)\n"
		"KERN: Welcome to kernel debugger output!\n"
		"KERN: boot_timeline: kernel_entry 1400000 us (+600000 us)\n"
		"KERN: boot_timeline: boot_fs_mounted 3200000 us (+1800000 us)\n"
		"KERN: boot_timeline: broken line\n";
	auto milestones = rb::ParseBootTimeline(syslog);
	CHECK(milestones.size() == 3);	// only the last boot
	if (milestones.size() == 3) {
		CHECK(milestones[0].first == "loader_entry" && milestones[0].second == 800000);
		CHECK(milestones[2].first == "boot_fs_mounted" && milestones[2].second == 3200000);
	}
	CHECK(rb::ParseBootTimeline("no milestones\n").empty());
	CHECK(rb::BootTimelineClass("kernel_entry") == "verdict"
		&& rb::BootTimelineClass("init_modules") == "info");
}


void
TestHistoryFormat()
{
	std::vector<rb::HistoryEntry> entries;
	double sentinel[] = {85.4, 85.3, 85.5, 85.4, 80.0};
	for (int i = 0; i < 5; i++) {
		rb::HistoryEntry entry;
		entry.run = "r" + std::to_string(i);
		entry.machine = i == 2 ? "other" : "pi";
		entry.tier = "quick";
		entry.identityId = i < 3 ? "aaaa" : "bbbb";
		entry.medians["sentinel/sentinel/sha256_16k_mbps"] = sentinel[i];
		entry.medians["kernel/fork_0/us_per_fork"] = 760 + i;
		entries.push_back(entry);
	}
	std::string text = rb::FormatHistory(entries, "kernel/*", "pi", 0.02);
	CHECK(text.find("== kernel/fork_0/us_per_fork") != std::string::npos);
	CHECK(text.find("sentinel") == std::string::npos);
	CHECK(text.find("r2") == std::string::npos);			// other machine
	CHECK(text.find("identity changed") != std::string::npos);
	text = rb::FormatHistory(entries, "sentinel/*", "", 0.02);
	CHECK(text.find("DRIFT") != std::string::npos);			// 80.0 vs ~85.4
	CHECK(text.find("DRIFT") == text.rfind("DRIFT"));		// only the last one
	CHECK(rb::FormatHistory(entries, "nothing/*", "", 0.02).find("no history rows") == 0);

	// Oldest first by run id, whatever the file order; no drift across a sentinel kit change.
	std::vector<rb::HistoryEntry> mixed;
	const char* runs[] = {"20261217T0300Z-new", "20261214T1500Z-old"};
	double values[] = {85.4, 123.6};
	const char* kits[] = {"rbsentinel", "openssl"};
	for (int i = 0; i < 2; i++) {
		rb::HistoryEntry entry;
		entry.run = runs[i];
		entry.machine = "pi";
		entry.identityId = "same";
		entry.medians["sentinel/sentinel/sha256_16k_mbps"] = values[i];
		entry.suiteKit["sentinel"] = kits[i];
		mixed.push_back(entry);
	}
	text = rb::FormatHistory(mixed, "sentinel/*", "", 0.02);
	CHECK(text.find("20261214T1500Z-old") < text.find("20261217T0300Z-new"));
	CHECK(text.find("suite kit changed") != std::string::npos && text.find("DRIFT") == std::string::npos);

	std::map<std::string, std::string> identity = {{"/b", "2"}, {"/a", "1"}};
	CHECK(rb::IdentityId(identity).size() == 12 && rb::IdentityId(identity)
		!= rb::IdentityId({{"/a", "1"}}));
}


void
TestImportLegacy(const std::string& fixtures)
{
	std::string root = TempDir();
	rb::CommandContext context;
	context.runRoot = root;
	std::string outPath = root + "/out.txt";
	FILE* out = fopen(outPath.c_str(), "w");
	context.out = out;
	context.err = out;
	int result = rb::ImportLegacyCommand({"--legacy-machine", "pi4", "--legacy-env",
		"bare-metal", fixtures + "/legacy"}, context);
	int again = rb::ImportLegacyCommand({"--legacy-machine", "pi4", fixtures + "/legacy"},
		context);
	fclose(out);
	std::string text;
	rb::ReadFile(outPath, &text);
	CHECK(result == 0 && again == 0);
	CHECK(text.find("8 run(s) added") != std::string::npos
		&& text.find("0 run(s) added") != std::string::npos);
	int skipped;
	std::vector<rb::HistoryEntry> entries = rb::ReadHistory(rb::HistoryPath(root), &skipped);
	CHECK(entries.size() == 8 && skipped == 0);
	if (!entries.empty()) {
		CHECK(entries[0].schema == 1 && entries[0].machine == "pi4");
		CHECK(entries[0].identity.count("kernel_arm64") == 1);
		CHECK(entries[0].medians.count("kernel/fork_0/us_per_fork") == 1);
	}
	rb::RemoveTree(root);
}

}	// namespace


void
RunStage5Tests(const std::string& fixtures)
{
	TestCampaignFile();
	TestStampLine();
	TestConsumeStamp();
	TestBootTimeline();
	TestHistoryFormat();
	TestImportLegacy(fixtures);
}
