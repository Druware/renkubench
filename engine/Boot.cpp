/**
 * @file Boot.cpp
 * @brief Boot stamp line, stamp consumption, boot timeline parsing.
 */
#include "Boot.h"

#include "FileUtil.h"

#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace rb {

namespace {

const char* const kCreatedHeader = "#!/bin/sh\n# created by renkubench boot-stamp\n";

std::vector<std::string>
Lines(const std::string& text)
{
	std::vector<std::string> lines;
	std::istringstream stream(text);
	std::string line;
	while (std::getline(stream, line))
		lines.push_back(line);
	return lines;
}


bool
HasMarker(const std::string& line)
{
	return line.find(StampMarker()) != std::string::npos;
}


std::string
ShellQuote(const std::string& text)
{
	std::string quoted = "'";
	for (char c : text) {
		if (c == '\'')
			quoted += "'\\''";
		else
			quoted += c;
	}
	return quoted + "'";
}

}	// namespace


const char*
StampMarker()
{
	return "# RENKUBENCH-BOOT-STAMP";
}


std::string
StampLine(const std::string& kitDir, const std::string& stampPath)
{
	std::string helper = ShellQuote(kitDir + "/rb_stamp");
	return "[ -x " + helper + " ] && " + helper + " " + ShellQuote(stampPath) + " & "
		+ StampMarker() + " (remove with: renkubench boot-stamp --remove)";
}


std::string
StampPath(const std::string& runRoot)
{
	return runRoot + "/boot/stamp";
}


bool
InstallStampLine(const std::string& script, const std::string& line, std::string* message)
{
	std::string text;
	bool exists = ReadFile(script, &text);
	if (!exists) {
		size_t slash = script.rfind('/');
		if (slash != std::string::npos && !MakeDirectories(script.substr(0, slash))) {
			*message = "cannot create " + script.substr(0, slash);
			return false;
		}
		text = kCreatedHeader;
	}
	std::string updated;
	bool replaced = false;
	for (const std::string& existing : Lines(text)) {
		if (HasMarker(existing)) {
			if (!replaced)
				updated += line + "\n";
			replaced = true;
			continue;
		}
		updated += existing + "\n";
	}
	if (!replaced)
		updated += line + "\n";
	if (!WriteFile(script, updated)) {
		*message = "cannot write " + script;
		return false;
	}
	chmod(script.c_str(), 0755);
	*message = std::string(replaced ? "updated" : "added") + " the boot stamp line in " + script
		+ (exists ? "" : " (created the file)");
	return true;
}


bool
RemoveStampLine(const std::string& script, std::string* message)
{
	std::string text;
	if (!ReadFile(script, &text)) {
		*message = script + " does not exist; nothing to remove";
		return true;
	}
	std::string kept;
	int removed = 0;
	for (const std::string& line : Lines(text)) {
		if (HasMarker(line))
			removed++;
		else
			kept += line + "\n";
	}
	if (removed == 0) {
		*message = "no boot stamp line in " + script;
		return true;
	}
	if (kept == kCreatedHeader) {
		if (unlink(script.c_str()) != 0) {
			*message = "cannot delete " + script;
			return false;
		}
		*message = "removed the boot stamp line and the file renkubench had created";
		return true;
	}
	if (!WriteFile(script, kept)) {
		*message = "cannot write " + script;
		return false;
	}
	*message = "removed " + std::to_string(removed) + " boot stamp line(s) from " + script;
	return true;
}


std::vector<std::string>
StampLines(const std::string& script)
{
	std::vector<std::string> lines;
	std::string text;
	if (ReadFile(script, &text)) {
		for (const std::string& line : Lines(text)) {
			if (HasMarker(line))
				lines.push_back(line);
		}
	}
	return lines;
}


StampResult
ConsumeStamp(const std::string& runRoot, const std::string& runId, const std::string& bootId,
	int64_t nowUs)
{
	StampResult result;
	std::string path = StampPath(runRoot);
	std::string text;
	if (!ReadFile(path, &text))
		return result;
	std::istringstream fields(text);
	long long systemTime = 0;
	std::string stampBoot;
	if (!(fields >> systemTime >> stampBoot)) {
		result.status = "unreadable";
		result.reason = "stamp file is not \"<us> <boot id>\"";
		rename(path.c_str(), (path + ".stale-" + runId).c_str());
		return result;
	}
	// Boot ids are compared like resume does: numbers within 2 s (clock adjustments).
	char* end1;
	char* end2;
	long long a = strtoll(stampBoot.c_str(), &end1, 10);
	long long b = strtoll(bootId.c_str(), &end2, 10);
	bool numeric = *end1 == '\0' && *end2 == '\0' && !stampBoot.empty() && !bootId.empty();
	bool sameBoot = numeric ? llabs(a - b) <= 2 : stampBoot == bootId;
	if (!sameBoot || systemTime <= 0 || systemTime > nowUs) {
		result.status = "stale";
		result.reason = !sameBoot ? "stamp from another boot (" + stampBoot + ", now " + bootId + ")"
			: "stamp time not in this boot";
		rename(path.c_str(), (path + ".stale-" + runId).c_str());
		return result;
	}
	result.status = "consumed";
	result.systemTimeUs = systemTime;
	rename(path.c_str(), (path + ".used-" + runId).c_str());
	return result;
}


std::vector<std::pair<std::string, int64_t>>
ParseBootTimeline(const std::string& syslog)
{
	std::vector<std::pair<std::string, int64_t>> milestones;
	std::vector<std::string> lines = Lines(syslog);
	// The last boot starts at its loader banner; without one, at its kernel banner.
	size_t start = 0;
	bool loader = false;
	for (size_t i = 0; i < lines.size(); i++) {
		if (lines[i].find("Welcome to the Haiku boot loader") != std::string::npos) {
			start = i;
			loader = true;
		} else if (lines[i].find("Welcome to kernel debugger output") != std::string::npos
			&& !(loader && i > start)) {
			start = i;
			loader = false;
		}
	}
	for (size_t i = start; i < lines.size(); i++) {
		size_t at = lines[i].find("boot_timeline: ");
		if (at == std::string::npos)
			continue;
		std::istringstream fields(lines[i].substr(at + 15));
		std::string name;
		long long us;
		std::string unit;
		if (fields >> name >> us >> unit && unit == "us")
			milestones.emplace_back(name, us);
	}
	return milestones;
}


std::string
BootTimelineClass(const std::string& milestone)
{
	// SPEC §5.4.5: verdict for the loader -> kernel -> boot fs milestones.
	for (const char* verdict : {"loader_entry", "kernel_entry", "boot_fs_mounted"}) {
		if (milestone == verdict)
			return "verdict";
	}
	return "info";
}

}	// namespace rb
