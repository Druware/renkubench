/**
 * @file Commands.cpp
 * @brief compare, report and calibrate.
 */
#include "Commands.h"

#include "Compare.h"
#include "FileUtil.h"
#include "History.h"
#include "Json.h"
#include "Report.h"
#include "RunData.h"

#include <algorithm>
#include <ctime>
#include <memory>
#include <set>
#include <sys/stat.h>

namespace rb {

namespace {

/** @brief Options shared by the commands. */
struct CommonOptions {
	bool markdown = false;
	bool timekeeping = false;
	std::string calibDir;
	LoadOptions load;
	std::vector<std::string> sideA, sideB;
	bool haveVs = false;
	std::vector<std::string> expect;
	std::string campaign;
};


std::string
Join(const std::vector<std::string>& items, const char* separator)
{
	std::string text;
	for (size_t i = 0; i < items.size(); i++)
		text += (i > 0 ? separator : "") + items[i];
	return text;
}


std::vector<std::string>
SplitList(const std::string& text)
{
	std::vector<std::string> items;
	std::string item;
	for (char c : text + ",") {
		if (c == ',') {
			if (!item.empty())
				items.push_back(item);
			item.clear();
		} else
			item += c;
	}
	return items;
}


/** @brief Parses the shared options; positional arguments go to sideA (sideB after --vs). */
bool
ParseOptions(const std::vector<std::string>& args, const CommandContext& context,
	CommonOptions* options)
{
	options->calibDir = context.runRoot + "/calib";
	options->load.suites = &context.suites;
	for (size_t i = 0; i < args.size(); i++) {
		const std::string& arg = args[i];
		bool hasValue = i + 1 < args.size();
		if (arg == "--md")
			options->markdown = true;
		else if (arg == "--timekeeping")
			options->timekeeping = true;
		else if (arg == "--vs")
			options->haveVs = true;
		else if (arg == "--calib-dir" && hasValue)
			options->calibDir = args[++i];
		else if (arg == "--legacy-machine" && hasValue)
			options->load.legacyMachine = args[++i];
		else if (arg == "--legacy-env" && hasValue)
			options->load.legacyEnv = args[++i];
		else if (arg == "--expect" && hasValue)
			options->expect = SplitList(args[++i]);
		else if (arg == "--campaign" && hasValue)
			options->campaign = args[++i];
		else if (arg.compare(0, 2, "--") == 0)
			return false;
		else
			(options->haveVs ? options->sideB : options->sideA).push_back(arg);
	}
	return true;
}


bool
IsDirectory(const std::string& path)
{
	struct stat info;
	return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}


/** @brief A run directory, or a run id under <run_root>/runs. */
std::string
ResolveRun(const std::string& arg, const CommandContext& context)
{
	if (IsDirectory(arg))
		return arg;
	std::string candidate = context.runRoot + "/runs/" + arg;
	return IsDirectory(candidate) ? candidate : arg;
}


bool
LoadAll(const std::vector<std::string>& args, const CommandContext& context,
	const LoadOptions& options, std::vector<std::unique_ptr<RunData>>* runs)
{
	for (const std::string& arg : args) {
		std::unique_ptr<RunData> run(new RunData);
		std::string error;
		if (!LoadRun(ResolveRun(arg, context), options, run.get(), &error)) {
			fprintf(context.err, "renkubench: %s\n", error.c_str());
			return false;
		}
		runs->push_back(std::move(run));
	}
	return true;
}


std::vector<const RunData*>
Pointers(const std::vector<std::unique_ptr<RunData>>& runs)
{
	std::vector<const RunData*> pointers;
	for (const auto& run : runs)
		pointers.push_back(run.get());
	return pointers;
}


/** @brief Machines with an NTP-checked run under <run_root>/runs (SPEC §6.2 b). */
std::set<std::string>
CheckedMachines(const CommandContext& context)
{
	std::set<std::string> machines;
	std::string runsDir = context.runRoot + "/runs";
	for (const std::string& name : ListNames(runsDir)) {
		std::string text, error;
		JsonValue json;
		if (!ReadFile(runsDir + "/" + name + "/run.json", &text)
			|| !ParseJson(text, &json, &error))
			continue;
		const JsonValue* clock = json.Get("clock");
		if (clock != nullptr && clock->String("status") == "ntp-checked")
			machines.insert(json.String("machine"));
	}
	return machines;
}


void
Usage(const CommandContext& context, const char* command)
{
	fprintf(context.err, "renkubench %s: bad arguments; see `renkubench --help`\n", command);
}

}	// namespace


int
CompareCommand(const std::vector<std::string>& args, const CommandContext& context)
{
	CommonOptions options;
	if (!ParseOptions(args, context, &options) || options.sideA.empty()
		|| (options.haveVs && options.sideB.empty())) {
		Usage(context, "compare");
		return 2;
	}
	std::vector<std::unique_ptr<RunData>> runsA, runsB;
	if (!LoadAll(options.sideA, context, options.load, &runsA)
		|| !LoadAll(options.sideB, context, options.load, &runsB))
		return 1;

	std::vector<const RunData*> a, b;
	if (options.haveVs) {
		a = Pointers(runsA);
		b = Pointers(runsB);
	} else if (runsA.size() == 1) {
		fputs(FormatRunSummary(*runsA[0], options.markdown).c_str(), context.out);
		return 0;
	} else if (runsA.size() == 2) {
		a = {runsA[0].get()};
		b = {runsA[1].get()};
	} else {
		for (const auto& run : runsA) {
			if (run->side == "A")
				a.push_back(run.get());
			else if (run->side == "B")
				b.push_back(run.get());
			else {
				fprintf(context.err, "renkubench: %s has no campaign side; use --vs\n",
					run->id.c_str());
				return 2;
			}
		}
		if (a.empty() || b.empty()) {
			fprintf(context.err, "renkubench: need runs of side A and side B\n");
			return 2;
		}
	}
	CompareOptions compareOptions;
	compareOptions.suites = &context.suites;
	compareOptions.calibDir = options.calibDir;
	compareOptions.timekeeping = options.timekeeping;
	compareOptions.checkedMachines = CheckedMachines(context);
	compareOptions.expectChanged = options.expect;
	Comparison comparison = Compare(a, b, compareOptions);
	fputs(FormatComparison(comparison, options.markdown).c_str(), context.out);
	return 0;
}


int
ReportCommand(const std::vector<std::string>& args, const CommandContext& context)
{
	CommonOptions options;
	if (!ParseOptions(args, context, &options) || options.sideA.size() != 1
		|| options.haveVs) {
		Usage(context, "report");
		return 2;
	}
	const std::string& campaign = options.sideA[0];
	std::vector<std::unique_ptr<RunData>> runs;
	std::string runsDir = context.runRoot + "/runs";
	// The campaign file lists the runs (SPEC §7.1); older campaigns without one are
	// found through the runs' campaign field.
	Campaign file;
	std::string error;
	std::string path = CampaignPath(context.runRoot, campaign);
	std::string fileText;
	bool haveFile = ReadFile(path, &fileText);
	if (haveFile && !LoadCampaign(path, context.parseSettings, &file, &error)) {
		fprintf(context.err, "renkubench: %s\n", error.c_str());
		return 1;
	}
	std::vector<std::string> names;
	if (haveFile) {
		for (const CampaignRun& entry : file.runs)
			names.push_back(entry.id);
	} else
		names = ListNames(runsDir);
	for (const std::string& name : names) {
		std::unique_ptr<RunData> run(new RunData);
		if (LoadRun(runsDir + "/" + name, options.load, run.get(), &error)
			&& run->campaign == campaign)
			runs.push_back(std::move(run));
		else if (haveFile)
			fprintf(context.err, "renkubench: campaign run %s: %s\n", name.c_str(),
				error.c_str());
	}
	std::vector<const RunData*> a, b;
	for (const auto& run : runs)
		(run->side == "A" ? a : b).push_back(run.get());
	auto byBlock = [](const RunData* x, const RunData* y) { return x->block < y->block; };
	std::sort(a.begin(), a.end(), byBlock);
	std::sort(b.begin(), b.end(), byBlock);
	if (a.empty() || b.empty()) {
		fprintf(context.err, "renkubench: campaign %s has %zu side A and %zu side B runs; "
			"a report needs both sides\n", campaign.c_str(), a.size(), b.size());
		return 1;
	}
	CompareOptions compareOptions;
	compareOptions.suites = &context.suites;
	compareOptions.calibDir = options.calibDir;
	compareOptions.timekeeping = options.timekeeping;
	compareOptions.checkedMachines = CheckedMachines(context);
	compareOptions.expectChanged = !options.expect.empty() ? options.expect : file.expect;
	Comparison comparison = Compare(a, b, compareOptions);
	std::string dir = context.runRoot + "/campaigns/" + campaign;
	std::string markdown = FormatComparison(comparison, true);
	std::string text = FormatComparison(comparison, false);
	if (!MakeDirectories(dir) || !WriteFile(dir + "/report.md", markdown)
		|| !WriteFile(dir + "/compare.txt", text)) {
		fprintf(context.err, "renkubench: cannot write %s\n", dir.c_str());
		return 1;
	}
	fputs((options.markdown ? markdown : text).c_str(), context.out);
	fprintf(context.out, "\nwritten: %s/report.md, %s/compare.txt\n", dir.c_str(), dir.c_str());
	return 0;
}


int
CalibrateCommand(const std::vector<std::string>& args, const CommandContext& context)
{
	CommonOptions options;
	if (!ParseOptions(args, context, &options) || options.haveVs
		|| (options.campaign.empty() && (options.sideA.empty() || options.sideA.size() % 2 != 0))
		|| (!options.campaign.empty() && !options.sideA.empty())) {
		Usage(context, "calibrate");
		return 2;
	}
	if (!options.campaign.empty()) {
		// The pairs (A_k, B_k) of a calibration campaign, in block order.
		Campaign campaign;
		std::string error;
		if (!LoadCampaign(CampaignPath(context.runRoot, options.campaign), context.parseSettings,
				&campaign, &error)) {
			fprintf(context.err, "renkubench: %s\n", error.c_str());
			return 1;
		}
		if (!campaign.calibration)
			fprintf(context.out, "note: campaign %s was not created with --calibration\n",
				campaign.name.c_str());
		for (int block = 1; ; block++) {
			std::string x, y;
			for (const CampaignRun& run : campaign.runs) {
				if (run.block == block && run.side == "A")
					x = run.id;
				if (run.block == block && run.side == "B")
					y = run.id;
			}
			if (x.empty() || y.empty())
				break;
			options.sideA.push_back(x);
			options.sideA.push_back(y);
		}
		if (options.sideA.empty()) {
			fprintf(context.err, "renkubench: campaign %s has no complete A/B block pair\n",
				campaign.name.c_str());
			return 1;
		}
	}
	std::vector<std::unique_ptr<RunData>> runs;
	if (!LoadAll(options.sideA, context, options.load, &runs))
		return 1;
	std::vector<std::pair<const RunData*, const RunData*>> pairs;
	for (size_t i = 0; i < runs.size(); i += 2)
		pairs.emplace_back(runs[i].get(), runs[i + 1].get());

	std::vector<std::string> suites;
	for (const auto& run : runs) {
		for (const ResultRow& row : run->rows) {
			if (row.suite != "sentinel"
				&& std::find(suites.begin(), suites.end(), row.suite) == suites.end())
				suites.push_back(row.suite);
		}
	}
	int written = 0;
	for (const std::string& suite : suites) {
		Calibration calibration;
		std::string error;
		if (!Calibrate(pairs, suite, &calibration, &error)) {
			fprintf(context.err, "renkubench: calibrate %s: %s\n", suite.c_str(), error.c_str());
			continue;
		}
		std::string dir = options.calibDir + "/" + calibration.fingerprint;
		std::string path = dir + "/" + suite;
		if (!MakeDirectories(dir) || !WriteFile(path, FormatCalibration(calibration))) {
			fprintf(context.err, "renkubench: cannot write %s\n", path.c_str());
			return 1;
		}
		int demoted = 0;
		for (const CalibrationMetric& metric : calibration.metrics)
			demoted += metric.demoted ? 1 : 0;
		fprintf(context.out, "%s: %d A/A pair(s), %zu metrics, %d demoted to info (A/A spread "
			"> 10 %%), A/A: %d of %d eligible metrics flagged by compare.py's rule -> %s\n",
			suite.c_str(), calibration.pairs, calibration.metrics.size(), demoted,
			calibration.aaFlagged, calibration.eligible, path.c_str());
		if (calibration.pairs < 2)
			fprintf(context.out, "%s: note: V8 needs at least 2 A/A pairs before verdicts\n",
				suite.c_str());
		written++;
	}
	return written > 0 ? 0 : 1;
}



int
CampaignCommand(const std::vector<std::string>& args, const CommandContext& context)
{
	std::string dir = context.runRoot + "/campaigns";
	if (args.empty()) {
		int count = 0;
		for (const std::string& name : ListNames(dir)) {
			if (name.size() <= 9 || name.compare(name.size() - 9, 9, ".campaign") != 0)
				continue;
			Campaign campaign;
			std::string error;
			if (LoadCampaign(dir + "/" + name, context.parseSettings, &campaign, &error))
				fprintf(context.out, "%-24s %-7s %-6s %-20s %zu/%zu runs  %s\n",
					campaign.name.c_str(), campaign.mode.c_str(), campaign.tier.c_str(),
					Join(campaign.suites, ",").c_str(), campaign.runs.size(),
					campaign.order.size(), NextHint(campaign).c_str());
			else
				fprintf(context.out, "%s: %s\n", name.c_str(), error.c_str());
			count++;
		}
		if (count == 0)
			fprintf(context.out, "no campaigns in %s\n", dir.c_str());
		return 0;
	}

	std::string name = args[0];
	bool next = false, create = false;
	Campaign created;
	created.name = name;
	for (size_t i = 1; i < args.size(); i++) {
		const std::string& arg = args[i];
		bool hasValue = i + 1 < args.size();
		if (arg == "--next")
			next = true;
		else if (arg == "--create")
			create = true;
		else if (arg == "--calibration")
			created.calibration = true;
		else if (arg == "--tier" && hasValue)
			created.tier = args[++i];
		else if (arg == "--suites" && hasValue)
			created.suites = SplitList(args[++i]);
		else if (arg == "--mode" && hasValue)
			created.mode = args[++i];
		else if (arg == "--order" && hasValue)
			created.order = NormalizeOrder(args[++i]);
		else if (arg == "--expect" && hasValue)
			created.expect = SplitList(args[++i]);
		else {
			Usage(context, "campaign");
			return 2;
		}
	}
	std::string path = CampaignPath(context.runRoot, name);
	if (create) {
		std::sort(created.suites.begin(), created.suites.end());
		std::string text;
		if (ReadFile(path, &text)) {
			fprintf(context.err, "renkubench: campaign %s exists already\n", name.c_str());
			return 1;
		}
		if (created.tier.empty() || created.suites.empty() || created.order.empty()
			|| (created.mode != "image" && created.mode != "overlay")) {
			Usage(context, "campaign");
			return 2;
		}
		time_t now = time(nullptr);
		struct tm parts;
		gmtime_r(&now, &parts);
		char stamp[32];
		strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%SZ", &parts);
		created.created = stamp;
		if (!MakeDirectories(dir) || !WriteFile(path, FormatCampaign(created))) {
			fprintf(context.err, "renkubench: cannot write %s\n", path.c_str());
			return 1;
		}
	}

	Campaign campaign;
	std::string error;
	if (!LoadCampaign(path, context.parseSettings, &campaign, &error)) {
		fprintf(context.err, "renkubench: %s\n", error.c_str());
		return 1;
	}
	if (next) {
		fprintf(context.out, "%s\n", NextHint(campaign).c_str());
		return 0;
	}
	fprintf(context.out, "campaign     %s%s\nmode         %s\ntier         %s\nsuites       %s\n",
		campaign.name.c_str(), campaign.calibration ? " (A/A calibration)" : "",
		campaign.mode.c_str(), campaign.tier.c_str(), Join(campaign.suites, ",").c_str());
	if (!campaign.expect.empty())
		fprintf(context.out, "expect       %s\n", Join(campaign.expect, ",").c_str());
	fprintf(context.out, "created      %s\norder       ", campaign.created.c_str());
	int doneA = campaign.RunsOn("A"), doneB = campaign.RunsOn("B");
	int nextIndex = campaign.NextIndex();
	for (size_t i = 0; i < campaign.order.size(); i++) {
		bool done = campaign.order[i] == 'A' ? doneA-- > 0 : doneB-- > 0;
		fprintf(context.out, " %c%s", campaign.order[i], done ? "(done)"
			: static_cast<int>(i) == nextIndex ? "(next)" : "");
	}
	fprintf(context.out, "\nruns         %zu of %zu\n", campaign.runs.size(), campaign.order.size());
	int problems = 0;
	for (const CampaignRun& run : campaign.runs) {
		fprintf(context.out, "  %s  side %s block %d  identity %s\n", run.id.c_str(),
			run.side.c_str(), run.block, run.identity.c_str());
		problems += run.identity != "ok" ? 1 : 0;
	}
	fprintf(context.out, "status       %s%s\n%s\n", nextIndex < 0 ? "complete" : "in progress",
		problems == 0 ? "" : (", " + std::to_string(problems)
			+ " run(s) with an identity problem: verdicts will be withheld").c_str(),
		NextHint(campaign).c_str());
	return 0;
}


int
HistoryCommand(const std::vector<std::string>& args, const CommandContext& context)
{
	std::string metric = "*", machine;
	for (size_t i = 0; i < args.size(); i++) {
		bool hasValue = i + 1 < args.size();
		if (args[i] == "--metric" && hasValue)
			metric = args[++i];
		else if (args[i] == "--machine" && hasValue)
			machine = args[++i];
		else {
			Usage(context, "history");
			return 2;
		}
	}
	int skipped = 0;
	std::vector<HistoryEntry> entries = ReadHistory(HistoryPath(context.runRoot), &skipped);
	if (entries.empty()) {
		fprintf(context.out, "no history in %s\n", HistoryPath(context.runRoot).c_str());
		return 0;
	}
	fputs(FormatHistory(entries, metric, machine, context.sentinelDriftMax).c_str(), context.out);
	if (skipped > 0)
		fprintf(context.out, "(%d malformed history line(s) skipped)\n", skipped);
	return 0;
}


int
ImportLegacyCommand(const std::vector<std::string>& args, const CommandContext& context)
{
	CommonOptions options;
	if (!ParseOptions(args, context, &options) || options.sideA.empty() || options.haveVs) {
		Usage(context, "import-legacy");
		return 2;
	}
	int added = 0, skipped = 0, failed = 0;
	for (const std::string& arg : options.sideA) {
		std::vector<std::string> dirs;
		std::string probe;
		if (ReadFile(arg + "/state/mode.txt", &probe))
			dirs.push_back(arg);
		else {
			for (const std::string& name : ListNames(arg)) {
				if (ReadFile(arg + "/" + name + "/state/mode.txt", &probe))
					dirs.push_back(arg + "/" + name);
			}
		}
		for (const std::string& dir : dirs) {
			RunData run;
			std::string error;
			std::string json;
			if (ReadFile(dir + "/run.json", &json)) {
				skipped++;	// a renkubench run, not a harness run
				continue;
			}
			if (!LoadRun(dir, options.load, &run, &error)) {
				fprintf(context.err, "renkubench: %s\n", error.c_str());
				failed++;
				continue;
			}
			bool wasAdded;
			if (!AppendHistory(context.runRoot, run, &wasAdded)) {
				fprintf(context.err, "renkubench: cannot write %s\n",
					HistoryPath(context.runRoot).c_str());
				return 1;
			}
			(wasAdded ? added : skipped)++;
		}
	}
	fprintf(context.out, "import-legacy: %d run(s) added to %s, %d skipped (already there or "
		"not harness runs), %d failed\n", added, HistoryPath(context.runRoot).c_str(), skipped,
		failed);
	return failed == 0 ? 0 : 1;
}

}	// namespace rb
