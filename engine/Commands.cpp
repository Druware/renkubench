/**
 * @file Commands.cpp
 * @brief compare, report and calibrate.
 */
#include "Commands.h"

#include "Compare.h"
#include "FileUtil.h"
#include "Json.h"
#include "Report.h"
#include "RunData.h"

#include <algorithm>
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
};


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
	for (const std::string& name : ListNames(runsDir)) {
		std::unique_ptr<RunData> run(new RunData);
		std::string error;
		if (LoadRun(runsDir + "/" + name, options.load, run.get(), &error)
			&& run->campaign == campaign)
			runs.push_back(std::move(run));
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
	if (!ParseOptions(args, context, &options) || options.haveVs || options.sideA.empty()
		|| options.sideA.size() % 2 != 0) {
		Usage(context, "calibrate");
		return 2;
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

}	// namespace rb
