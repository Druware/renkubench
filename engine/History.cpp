/**
 * @file History.cpp
 * @brief history.jsonl writing, reading and the history listing.
 */
#include "History.h"

#include "FileUtil.h"
#include "Json.h"
#include "Results.h"
#include "Sha256.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fnmatch.h>
#include <set>
#include <sstream>

namespace rb {

namespace {

bool
Valid(const ResultRow& row)
{
	return row.hasValue && !row.HasFlag("CONTAMINATED") && !row.HasFlag("NO_DATA")
		&& !row.HasFlag("TIMEOUT");
}


std::string
FormatValue(double value)
{
	char buffer[32];
	snprintf(buffer, sizeof(buffer), "%.6g", value);
	return buffer;
}

}	// namespace


std::string
HistoryPath(const std::string& runRoot)
{
	return runRoot + "/history.jsonl";
}


std::string
IdentityId(const std::map<std::string, std::string>& identity)
{
	std::string text;
	for (const auto& entry : identity)
		text += entry.first + " " + entry.second + "\n";
	return Sha256Hex(text).substr(0, 12);
}


std::string
HistoryLine(const RunData& run)
{
	// Medians per suite/bench/metric over the valid reps of the run.
	std::map<std::string, std::vector<double>> values;
	for (const ResultRow& row : run.rows) {
		if (Valid(row))
			values[row.suite + "/" + row.bench + "/" + row.metric].push_back(row.value);
	}
	std::string medians;
	for (const auto& entry : values) {
		medians += (medians.empty() ? "" : ",") + JsonString(entry.first) + ":"
			+ JsonNumber(Summarize(entry.second).median);
	}
	std::string identity;
	for (const auto& entry : run.identity) {
		std::string name = entry.first.substr(entry.first.rfind('/') + 1);
		identity += (identity.empty() ? "" : ",") + JsonString(name) + ":"
			+ JsonString(entry.second.substr(0, 12));
	}
	std::string kits;
	for (const auto& entry : run.suiteKit)
		kits += (kits.empty() ? "" : ",") + JsonString(entry.first) + ":" + JsonString(entry.second);
	return "{\"schema\":" + std::to_string(run.schema) + ",\"run\":" + JsonString(run.id)
		+ ",\"machine\":" + JsonString(run.machine) + ",\"arch\":" + JsonString(run.arch)
		+ ",\"env\":" + JsonString(run.env)
		+ ",\"campaign\":" + (run.campaign.empty() ? "null" : JsonString(run.campaign))
		+ ",\"side\":" + (run.side.empty() ? "null" : JsonString(run.side))
		+ ",\"tier\":" + JsonString(run.tier) + ",\"mode\":" + JsonString(run.mode)
		+ ",\"frontend\":" + JsonString(run.frontend) + ",\"kit\":" + JsonString(run.kitId)
		+ ",\"clock\":" + (run.clockChecked ? "\"ntp-checked\"" : "\"unchecked\"")
		+ ",\"done\":" + JsonString(run.done)
		+ ",\"identity_id\":" + JsonString(IdentityId(run.identity))
		+ ",\"identity\":{" + identity + "},\"suite_kit\":{" + kits + "}"
		+ ",\"medians\":{" + medians + "}}";
}


std::vector<HistoryEntry>
ReadHistory(const std::string& path, int* skipped)
{
	std::vector<HistoryEntry> entries;
	*skipped = 0;
	std::string text;
	if (!ReadFile(path, &text))
		return entries;
	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line)) {
		if (line.empty())
			continue;
		JsonValue json;
		std::string error;
		if (!ParseJson(line, &json, &error) || json.String("run").empty()) {
			(*skipped)++;
			continue;
		}
		HistoryEntry entry;
		entry.schema = static_cast<int>(json.Number("schema", 2));
		entry.run = json.String("run");
		entry.machine = json.String("machine");
		entry.campaign = json.String("campaign");
		entry.side = json.String("side");
		entry.tier = json.String("tier");
		entry.kit = json.String("kit");
		entry.identityId = json.String("identity_id");
		if (const JsonValue* identity = json.Get("identity")) {
			for (const auto& member : identity->object)
				entry.identity[member.first] = member.second.string;
		}
		if (const JsonValue* kits = json.Get("suite_kit")) {
			for (const auto& member : kits->object)
				entry.suiteKit[member.first] = member.second.string;
		}
		if (const JsonValue* medians = json.Get("medians")) {
			for (const auto& member : medians->object) {
				if (member.second.type == JsonValue::Type::kNumber)
					entry.medians[member.first] = member.second.number;
			}
		}
		entries.push_back(entry);
	}
	return entries;
}


bool
AppendHistory(const std::string& runRoot, const RunData& run, bool* added)
{
	*added = false;
	int skipped;
	for (const HistoryEntry& entry : ReadHistory(HistoryPath(runRoot), &skipped)) {
		if (entry.run == run.id)
			return true;
	}
	if (!MakeDirectories(runRoot) || !AppendFile(HistoryPath(runRoot), HistoryLine(run) + "\n"))
		return false;
	*added = true;
	return true;
}


std::string
FormatHistory(const std::vector<HistoryEntry>& unsorted, const std::string& metricGlob,
	const std::string& machine, double driftLimit)
{
	std::vector<HistoryEntry> entries = unsorted;
	std::stable_sort(entries.begin(), entries.end(),
		[](const HistoryEntry& a, const HistoryEntry& b) { return a.run < b.run; });
	std::vector<std::string> metrics;
	std::set<std::string> seen;
	for (const HistoryEntry& entry : entries) {
		if (!machine.empty() && entry.machine != machine)
			continue;
		for (const auto& median : entry.medians) {
			if (fnmatch(metricGlob.c_str(), median.first.c_str(), 0) == 0
				&& seen.insert(median.first).second)
				metrics.push_back(median.first);
		}
	}
	std::sort(metrics.begin(), metrics.end());
	if (metrics.empty())
		return "no history rows match " + metricGlob + "\n";

	std::ostringstream out;
	for (const std::string& metric : metrics) {
		bool sentinel = metric.compare(0, 9, "sentinel/") == 0;
		out << "== " << metric << "\n";
		char header[200];
		snprintf(header, sizeof(header), "%-44s %-14s %-4s %-5s %12s  %-12s %-12s %s\n", "run",
			"campaign", "side", "tier", "median", "identity", "kit", "note");
		out << header;
		std::string suite = metric.substr(0, metric.find('/'));
		std::string previousIdentity, previousKit;
		bool first = true;
		std::vector<double> earlier;
		for (const HistoryEntry& entry : entries) {
			if (!machine.empty() && entry.machine != machine)
				continue;
			auto found = entry.medians.find(metric);
			if (found == entry.medians.end())
				continue;
			std::string note;
			auto kit = entry.suiteKit.find(suite);
			std::string suiteKit = kit == entry.suiteKit.end() ? std::string() : kit->second;
			if (!first && entry.identityId != previousIdentity)
				note = "identity changed";
			if (!first && suiteKit != previousKit) {
				note += std::string(note.empty() ? "" : "; ") + "suite kit changed";
				earlier.clear();	// another instrument: no drift comparison across it
			}
			previousIdentity = entry.identityId;
			previousKit = suiteKit;
			first = false;
			if (sentinel && !earlier.empty()) {
				std::vector<double> window(earlier.end() - std::min<size_t>(5, earlier.size()),
					earlier.end());
				double typical = Summarize(window).median;
				if (typical != 0 && std::fabs(found->second - typical) / typical > driftLimit)
					note += std::string(note.empty() ? "" : "; ") + "DRIFT vs typical "
						+ FormatValue(typical) + " (recalibrate)";
			}
			if (sentinel)
				earlier.push_back(found->second);
			if (entry.schema == 1)
				note += std::string(note.empty() ? "" : "; ") + "shell harness";
			char line[300];
			snprintf(line, sizeof(line), "%-44s %-14s %-4s %-5s %12s  %-12s %-12s %s\n",
				entry.run.c_str(), entry.campaign.empty() ? "-" : entry.campaign.c_str(),
				entry.side.empty() ? "-" : entry.side.c_str(), entry.tier.c_str(),
				FormatValue(found->second).c_str(), entry.identityId.c_str(),
				entry.kit.substr(0, 12).c_str(), note.c_str());
			out << line;
		}
		out << "\n";
	}
	return out.str();
}

}	// namespace rb
