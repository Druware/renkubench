/**
 * @file Report.cpp
 * @brief Text and Markdown rendering of comparisons and single runs.
 */
#include "Report.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <sstream>

namespace rb {

namespace {

std::string
Percent(double fraction, bool sign)
{
	char buffer[32];
	snprintf(buffer, sizeof(buffer), sign ? "%+.1f%%" : "%.1f%%", fraction * 100);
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


/** @brief Fixed-width (first two columns left-aligned) or Markdown table, as compare.py. */
std::string
Table(const std::vector<std::string>& headers,
	const std::vector<std::vector<std::string>>& rows, bool markdown)
{
	std::string out;
	if (markdown) {
		out = "| " + Join(headers, " | ") + " |\n|";
		for (size_t i = 0; i < headers.size(); i++)
			out += "---|";
		out += "\n";
		for (const auto& row : rows)
			out += "| " + Join(row, " | ") + " |\n";
		return out;
	}
	std::vector<size_t> widths;
	for (size_t i = 0; i < headers.size(); i++) {
		size_t width = headers[i].size();
		for (const auto& row : rows)
			width = std::max(width, row[i].size());
		widths.push_back(width);
	}
	auto line = [&widths](const std::vector<std::string>& cells) {
		std::string text;
		for (size_t i = 0; i < cells.size(); i++) {
			std::string pad(widths[i] - std::min(widths[i], cells[i].size()), ' ');
			text += (i > 0 ? "  " : "") + (i < 2 ? cells[i] + pad : pad + cells[i]);
		}
		while (!text.empty() && text.back() == ' ')
			text.pop_back();
		return text + "\n";
	};
	out = line(headers);
	std::vector<std::string> dashes;
	for (size_t width : widths)
		dashes.push_back(std::string(width, '-'));
	out += line(dashes);
	for (const auto& row : rows)
		out += line(row);
	return out;
}


std::string
Heading(int level, const std::string& text, bool markdown)
{
	if (markdown)
		return std::string(level, '#') + " " + text + "\n\n";
	return (level <= 2 ? "== " : "-- ") + text + "\n";
}


std::string
RunIds(const std::vector<const RunData*>& runs)
{
	std::vector<std::string> ids;
	for (const RunData* run : runs)
		ids.push_back(run->id);
	return Join(ids, ", ");
}


bool
IsInfoLabel(const MetricResult& metric)
{
	return metric.label == "info" || metric.label == "untrusted"
		|| metric.label == "info (A/A spread)";
}


std::string
Code(const std::string& text, bool markdown)
{
	return markdown ? "`" + text + "`" : text;
}

}	// namespace


std::string
FormatNumber(double value)
{
	char buffer[48];
	if (std::fabs(value) >= 1000)
		snprintf(buffer, sizeof(buffer), "%.0f", value);
	else if (std::fabs(value) >= 10)
		snprintf(buffer, sizeof(buffer), "%.1f", value);
	else
		snprintf(buffer, sizeof(buffer), "%.3g", value);
	return buffer;
}


std::string
FormatComparison(const Comparison& comparison, bool markdown)
{
	std::ostringstream out;
	if (comparison.a.empty() || comparison.b.empty()) {
		std::string text = (comparison.incomparable.empty() ? std::string("nothing to compare")
			: comparison.incomparable) + "\n";
		for (const std::string& run : comparison.discarded)
			text += "discarded (OVERLAY_NOT_APPLIED): " + run + "\n";
		return text;
	}
	const RunData& base = *comparison.a[0];
	const RunData& candidate = *comparison.b[0];
	bool vm = comparison.env.compare(0, 2, "vm") == 0;
	std::string bullet = markdown ? "- " : "  ";

	// 1. Header.
	out << Heading(markdown ? 2 : 1, "renkubench comparison: " + base.machine + ", "
		+ base.arch + ", " + base.cpuCount + " x " + base.cpuModel + ", " + comparison.env,
		markdown);
	if (vm) {
		out << (markdown ? "> **" : "") << "VM result (" << (base.hypervisor.empty()
				? std::string("hypervisor undeclared") : base.hypervisor) << ", "
			<< (base.acceleration.empty() ? std::string("acceleration undeclared")
				: base.acceleration)
			<< "). Subject to host scheduling, host thermal limits, virtualized timers and "
			"emulated devices; host conditions unknown. Not comparable to bare metal."
			<< (markdown ? "**" : "") << "\n\n";
	}
	if (!comparison.incomparable.empty())
		out << (markdown ? "**" : "") << "Comparison refused: " << comparison.incomparable
			<< (markdown ? "**" : "") << " (SPEC §8.6). Numbers are shown, no verdicts.\n\n";

	// 2. What was compared.
	out << Heading(3, "What was compared", markdown);
	out << bullet << "Base (A): " << comparison.a.size() << " run(s): " << RunIds(comparison.a)
		<< "; OS " << base.osBuild << "\n";
	out << bullet << "Candidate (B): " << comparison.b.size() << " run(s): "
		<< RunIds(comparison.b) << "; OS " << candidate.osBuild << "\n";
	out << bullet << "Mode: " << base.mode << (base.mode == "overlay"
			? " (candidate libraries via LIBRARY_PATH; each run is one block in one session)"
			: " (each run is one block)")
		<< "; tier " << base.tier << "; frontend "
		<< base.frontend << "; kit " << base.kitId
		<< (candidate.kitId != base.kitId ? " / " + candidate.kitId : "") << "\n";
	out << bullet << (base.mode == "overlay" ? "Changed (system files and overlay libraries): "
		: "Changed on machine: ");
	if (comparison.identity == "NO_CHANGE")
		out << "nothing (NO_CHANGE: all verdicts withheld)\n";
	else if (comparison.identity.compare(0, 10, "CONFOUNDED") == 0)
		out << comparison.identity << " (all verdicts withheld)\n";
	else {
		std::vector<std::string> names;
		for (const std::string& path : comparison.changedFiles)
			names.push_back(Code(path.substr(path.rfind('/') + 1), markdown));
		out << Join(names, ", ") << "\n";
	}
	out << "\n";

	// 3. Summary.
	out << Heading(3, "Summary", markdown);
	std::vector<std::string> counts;
	for (const auto& entry : comparison.labels)
		counts.push_back(entry.first + " " + std::to_string(entry.second));
	out << bullet << "Labels: " << Join(counts, ", ") << "\n";
	std::vector<std::string> blocking;
	for (const auto& entry : comparison.reasons)
		blocking.push_back(entry.first + " " + std::to_string(entry.second));
	out << bullet << "Blocking conditions (a metric can have several): "
		<< (blocking.empty() ? std::string("none") : Join(blocking, ", ")) << "\n";
	for (const SuiteResult& suite : comparison.suites) {
		out << bullet << suite.name << ": calibration " << suite.calibration;
		if (suite.calibrated)
			out << "; A/A: " << suite.aaFlagged << " of " << suite.aaEligible
				<< " eligible metrics flagged by compare.py's rule";
		if (!suite.refusal.empty())
			out << "; suite " << suite.refusal;
		out << "\n";
	}
	std::vector<std::vector<std::string>> significant;
	for (const SuiteResult& suite : comparison.suites) {
		for (const MetricResult& metric : suite.metrics) {
			if (metric.label.find("IMPROVEMENT") != std::string::npos
				|| metric.label.find("REGRESSION") != std::string::npos) {
				significant.push_back({suite.name + "/" + metric.bench, metric.metric,
					FormatNumber(metric.a.median), FormatNumber(metric.b.median),
					Percent(metric.gain, true), metric.label});
			}
		}
	}
	if (significant.empty())
		out << bullet << "Significant rows: none\n\n";
	else {
		out << "\n" << Table({"bench", "metric", "base", "cand", "gain", "verdict"},
			significant, markdown) << "\n";
	}

	// 4. One table per suite.
	std::vector<std::string> headers = {"bench", "metric", "n b/c", "blocks b/c", "base",
		"cand", "gain", "spread b/c", "verdict"};
	for (const SuiteResult& suite : comparison.suites) {
		out << Heading(3, "Suite " + suite.name + (suite.refusal.empty() ? ""
			: " (" + suite.refusal + ")"), markdown);
		std::vector<std::vector<std::string>> main, info;
		for (const MetricResult& metric : suite.metrics) {
			std::vector<std::string> row = {metric.bench, metric.metric,
				std::to_string(metric.a.n) + "/" + std::to_string(metric.b.n),
				std::to_string(metric.blocksA) + "/" + std::to_string(metric.blocksB),
				metric.a.n > 0 ? FormatNumber(metric.a.median) : "-",
				metric.b.n > 0 ? FormatNumber(metric.b.median) : "-",
				metric.hasGain ? Percent(metric.gain, true) : "-",
				Percent(metric.a.spread, false) + "/" + Percent(metric.b.spread, false),
				metric.label};
			(markdown && IsInfoLabel(metric) ? info : main).push_back(row);
		}
		if (!main.empty())
			out << Table(headers, main, markdown);
		if (!info.empty()) {
			out << "\n<details><summary>Info-class rows of " << suite.name << " ("
				<< info.size() << ")</summary>\n\n" << Table(headers, info, markdown)
				<< "\n</details>\n";
		}
		out << "\n";
	}

	// 5. Not measured.
	out << Heading(3, "Not measured", markdown);
	bool anySkipped = false;
	for (const SuiteResult& suite : comparison.suites) {
		for (const std::string& skip : suite.skipped) {
			out << bullet << suite.name << ": " << skip << "\n";
			anySkipped = true;
		}
	}
	if (!anySkipped)
		out << bullet << "nothing skipped\n";
	out << "\n";

	// 6. Flags and limitations.
	out << Heading(3, "Flags and limitations", markdown);
	for (const SuiteResult& suite : comparison.suites) {
		out << bullet << suite.name << ": " << suite.ignored
			<< " rows ignored (contaminated, no data, timeout), " << suite.flaggedThrottle
			<< " THROTTLE_SUSPECT, " << suite.flaggedCrash << " CRASH\n";
	}
	std::set<std::string> runFlags, quirks;
	bool clockChecked = true;
	for (const std::vector<const RunData*>* side : {&comparison.a, &comparison.b}) {
		for (const RunData* run : *side) {
			runFlags.insert(run->runFlags.begin(), run->runFlags.end());
			quirks.insert(run->quirks.begin(), run->quirks.end());
			clockChecked = clockChecked && run->clockChecked;
		}
	}
	out << bullet << "Clock: " << (clockChecked ? "NTP-checked" : "unchecked on at least one run"
		" (CLOCK_UNCHECKED blocks verdicts until the machine has an NTP-checked run, SPEC §6.2)")
		<< "\n";
	out << bullet << "Run flags: " << (runFlags.empty() ? std::string("none")
		: Join(std::vector<std::string>(runFlags.begin(), runFlags.end()), " ")) << "\n";
	out << bullet << "Quirks: " << (quirks.empty() ? std::string("none")
		: Join(std::vector<std::string>(quirks.begin(), quirks.end()), " ")) << "\n";
	if (vm)
		out << bullet << "VM: HOST_CONDITIONS_UNKNOWN (host load, thermal state and other "
			"guests cannot be checked from inside)\n";
	for (const std::string& run : comparison.discarded)
		out << bullet << "Discarded block (OVERLAY_NOT_APPLIED, SPEC §8.4): " << run << "\n";
	if (base.schema == 1 || candidate.schema == 1)
		out << bullet << "Includes shell-harness runs (schema 1, imported read-only; machine "
			"and environment as declared on the command line)\n";
	out << "\n";

	// 7. How to reproduce.
	out << Heading(3, "How to reproduce", markdown);
	std::set<std::string> suites;
	for (const SuiteResult& suite : comparison.suites)
		suites.insert(suite.name);
	std::string command = "renkubench run --suites "
		+ Join(std::vector<std::string>(suites.begin(), suites.end()), ",") + " --tier "
		+ base.tier;
	out << bullet << "Side A: boot the base image, then " << Code(command + " --label "
		+ base.label, markdown) << " (" << comparison.a.size() << " runs)\n";
	out << bullet << "Side B: boot the candidate image, then " << Code(command + " --label "
		+ candidate.label, markdown) << " (" << comparison.b.size() << " runs)\n";
	out << bullet << "Kit " << base.kitId << ", app " << base.appVersion << "\n";
	return out.str();
}


std::string
FormatRunSummary(const RunData& run, bool markdown)
{
	std::ostringstream out;
	out << Heading(markdown ? 2 : 1, "run " + run.id + ": " + run.machine + ", " + run.arch
		+ ", " + run.env + ", tier " + run.tier, markdown);
	std::vector<std::string> suites;
	for (const ResultRow& row : run.rows) {
		if (std::find(suites.begin(), suites.end(), row.suite) == suites.end())
			suites.push_back(row.suite);
	}
	for (const std::string& suite : suites) {
		std::vector<std::pair<std::string, std::string>> keys;
		int ignored = 0, throttle = 0, crash = 0;
		for (const ResultRow& row : run.rows) {
			if (row.suite != suite)
				continue;
			throttle += row.HasFlag("THROTTLE_SUSPECT") ? 1 : 0;
			crash += row.HasFlag("CRASH") ? 1 : 0;
			bool valid = row.hasValue && !row.HasFlag("CONTAMINATED")
				&& !row.HasFlag("NO_DATA") && !row.HasFlag("TIMEOUT");
			if (!valid) {
				ignored++;
				continue;
			}
			auto key = std::make_pair(row.bench, row.metric);
			if (std::find(keys.begin(), keys.end(), key) == keys.end())
				keys.push_back(key);
		}
		std::vector<std::vector<std::string>> rows;
		for (const auto& key : keys) {
			std::vector<double> values;
			std::string unit, klass;
			for (const ResultRow& row : run.rows) {
				if (row.suite == suite && row.bench == key.first && row.metric == key.second
					&& row.hasValue && !row.HasFlag("CONTAMINATED") && !row.HasFlag("NO_DATA")
					&& !row.HasFlag("TIMEOUT")) {
					values.push_back(row.value);
					unit = row.unit;
					klass = row.klass;
				}
			}
			Summary summary = Summarize(values);
			rows.push_back({key.first, key.second, unit, std::to_string(summary.n),
				FormatNumber(summary.median), FormatNumber(summary.min),
				FormatNumber(summary.max), Percent(summary.spread, false), klass});
		}
		out << Heading(3, "suite " + suite, markdown);
		if (ignored + throttle + crash > 0)
			out << ignored << " ignored (contaminated/no data/timeout), " << throttle
				<< " THROTTLE_SUSPECT, " << crash << " CRASH\n" << (markdown ? "\n" : "");
		if (!rows.empty())
			out << Table({"bench", "metric", "unit", "n", "median", "min", "max", "spread",
				"class"}, rows, markdown);
		out << "\n";
	}
	return out.str();
}

}	// namespace rb
