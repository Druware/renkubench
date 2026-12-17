/**
 * @file Plan.cpp
 * @brief Plan building.
 */
#include "Plan.h"

#include <algorithm>
#include <sstream>

namespace rb {

namespace {

std::string
ReplaceAll(std::string text, const std::string& from, const std::string& to)
{
	size_t pos = 0;
	while ((pos = text.find(from, pos)) != std::string::npos) {
		text.replace(pos, from.size(), to);
		pos += to.size();
	}
	return text;
}


Step
SentinelStep(const PlanOptions& options, int index)
{
	Step step;
	step.kind = StepKind::kSentinel;
	step.bench = "sentinel";
	step.rep = index;
	step.parser = "sentinel";
	step.argv = {options.kitDir + "/rb_sentinel", "--seconds",
		std::to_string(options.sentinelS)};
	step.timeoutS = options.sentinelTimeoutS;
	return step;
}

/**
 * @brief Why @p bench cannot run, or "" if it can. Resolves a program given
 *        without '/' through PATH and rewrites argv[0] to the full path.
 */
std::string
SkipReason(const SuiteSpec& suite, const BenchSpec& bench, const PlanOptions& options,
	std::vector<std::string>* argv)
{
	for (const std::vector<std::string>* caps : {&suite.requiredCaps, &bench.requiredCaps}) {
		for (const std::string& cap : *caps) {
			if (options.hasCapability && !options.hasCapability(cap))
				return "no-cap:" + cap;
		}
	}
	if (argv->empty())
		return "kit:missing";
	std::string& program = (*argv)[0];
	if (program.find('/') == std::string::npos) {
		std::string path = options.resolveProgram ? options.resolveProgram(program) : program;
		if (path.empty())
			return "no-cap:" + program;
		program = path;
		return "";
	}
	if (options.isExecutable && !options.isExecutable(program))
		return "kit:missing";
	return "";
}

}	// namespace


const char*
StepKindName(StepKind kind)
{
	switch (kind) {
		case StepKind::kSettle: return "settle";
		case StepKind::kWarmup: return "warmup";
		case StepKind::kSentinel: return "sentinel";
		case StepKind::kIdleCheck: return "idle";
		case StepKind::kBench: return "bench";
		case StepKind::kSkip: break;
	}
	return "skip";
}


std::vector<std::string>
ExpandCommand(const std::string& command, const std::string& kitDir,
	const std::string& tmpDir)
{
	std::vector<std::string> argv;
	std::istringstream words(command);
	std::string word;
	while (words >> word)
		argv.push_back(ReplaceAll(ReplaceAll(word, "{kit}", kitDir), "{tmp}", tmpDir));
	return argv;
}


bool
BuildPlan(const std::vector<SuiteSpec>& suites, const PlanOptions& options,
	std::vector<Step>* steps, std::string* error)
{
	const std::vector<std::string>& tiers = KnownTiers();
	if (std::find(tiers.begin(), tiers.end(), options.tier) == tiers.end()) {
		*error = "unknown tier '" + options.tier + "' (smoke, quick, full or browser)";
		return false;
	}

	std::vector<Step> plan;
	if (options.tier == "full") {
		Step settle;
		settle.kind = StepKind::kSettle;
		settle.settleUs = options.fullSettleUs;
		plan.push_back(settle);
	}
	if (options.tier != "smoke") {
		Step warmup;
		warmup.kind = StepKind::kWarmup;
		warmup.bench = "warmup";
		warmup.argv = {options.kitDir + "/rb_sentinel", "--threads",
			std::to_string(std::max(1, options.cpuCount)), "--seconds",
			std::to_string(options.warmupS)};
		warmup.timeoutS = options.warmupS + options.sentinelTimeoutS;
		plan.push_back(warmup);
	}

	int sentinels = 0;
	bool anyBench = false;
	for (const SuiteSpec& suite : suites) {
		std::vector<const BenchSpec*> benches;
		int maxReps = 0;
		for (const BenchSpec& bench : suite.benches) {
			auto tier = bench.tiers.find(options.tier);
			if (tier == bench.tiers.end())
				continue;
			benches.push_back(&bench);
			maxReps = std::max(maxReps, tier->second.reps);
		}
		if (benches.empty())
			continue;
		anyBench = true;

		std::vector<Step> steps;
		bool anyRunnable = false;
		for (int rep = 1; rep <= maxReps; rep++) {
			for (const BenchSpec* bench : benches) {
				const TierSpec& tier = bench->tiers.at(options.tier);
				if (rep > tier.reps)
					continue;
				Step step;
				step.kind = StepKind::kBench;
				step.suite = suite.name;
				step.bench = bench->id;
				step.rep = rep;
				step.parser = bench->parser;
				step.argv = ExpandCommand(tier.command, options.kitDir, options.tmpDir);
				step.timeoutS = bench->timeoutS;
				step.processes = bench->processes;
				step.parallel = bench->parallel == 0 ? std::max(1, options.cpuCount)
					: bench->parallel;
				step.httpd = bench->httpd;
				step.sampleMemory = bench->memory;
				std::string reason = SkipReason(suite, *bench, options, &step.argv);
				if (!reason.empty()) {
					step.kind = StepKind::kSkip;
					step.reason = reason;
				} else
					anyRunnable = true;
				steps.push_back(step);
			}
		}
		if (anyRunnable) {
			Step sentinel = SentinelStep(options, ++sentinels);
			sentinel.suite = suite.name;
			plan.push_back(sentinel);
			Step idle;
			idle.kind = StepKind::kIdleCheck;
			idle.suite = suite.name;
			plan.push_back(idle);
		}
		plan.insert(plan.end(), steps.begin(), steps.end());
	}
	if (!anyBench) {
		*error = "no bench of the selected suites runs in tier " + options.tier;
		return false;
	}
	plan.push_back(SentinelStep(options, ++sentinels));

	for (size_t i = 0; i < plan.size(); i++)
		plan[i].seq = static_cast<int>(i + 1);
	*steps = plan;
	return true;
}


std::string
FormatPlan(const std::vector<Step>& steps)
{
	std::string text;
	for (const Step& step : steps) {
		std::string command;
		for (const std::string& arg : step.argv)
			command += (command.empty() ? "" : " ") + arg;
		text += std::to_string(step.seq) + "\t" + StepKindName(step.kind) + "\t"
			+ (step.suite.empty() ? "-" : step.suite) + "\t"
			+ (step.bench.empty() ? "-" : step.bench) + "\t"
			+ std::to_string(step.rep) + "\t" + (command.empty() ? "-" : command)
			+ "\n";
	}
	return text;
}

}	// namespace rb
