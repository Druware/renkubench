/**
 * @file Manifest.cpp
 * @brief Suite manifest interpretation.
 */
#include "Manifest.h"

#include <algorithm>
#include <cstdlib>
#include <fnmatch.h>

namespace rb {

namespace {

/** @brief Positive decimal integer, or -1. */
int
ParsePositive(const std::string& text)
{
	if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos
		|| text.size() > 9)
		return -1;
	int value = atoi(text.c_str());
	return value > 0 ? value : -1;
}

}	// namespace


const std::vector<std::string>&
KnownTiers()
{
	static const std::vector<std::string> tiers = {"smoke", "quick", "full", "browser"};
	return tiers;
}


std::string
SuiteSpec::ClassOf(const std::string& metric) const
{
	for (const auto& entry : metricClass) {
		if (fnmatch(entry.first.c_str(), metric.c_str(), 0) == 0)
			return entry.second;
	}
	return "verdict";
}


bool
SuiteFromTree(const SettingsNode& root, SuiteSpec* suite, std::string* error)
{
	*suite = SuiteSpec();
	suite->name = root.Value("name");
	if (suite->name.empty()) {
		*error = "manifest has no name";
		return false;
	}
	suite->version = ParsePositive(root.Value("version"));
	if (suite->version < 0) {
		*error = suite->name + ": version must be a positive integer";
		return false;
	}
	if (const SettingsNode* node = root.Find("requires"))
		suite->requiredCaps = node->values;
	if (const SettingsNode* node = root.Find("kit_items"))
		suite->kitItems = node->values;
	std::string runnable = root.Value("runnable", "yes");
	if (runnable != "yes" && runnable != "no") {
		*error = suite->name + ": runnable must be yes or no";
		return false;
	}
	suite->runnable = runnable == "yes";
	if (const SettingsNode* node = root.Find("metric_class")) {
		for (const SettingsNode& entry : node->children) {
			std::string klass = entry.values.empty() ? "" : entry.values[0];
			if (klass != "verdict" && klass != "info") {
				*error = suite->name + ": metric_class " + entry.name
					+ " must be verdict or info";
				return false;
			}
			suite->metricClass.emplace_back(entry.name, klass);
		}
	}

	const std::vector<std::string>& tiers = KnownTiers();
	for (const SettingsNode& node : root.children) {
		if (node.name != "bench")
			continue;
		BenchSpec bench;
		bench.id = node.values.empty() ? "" : node.values[0];
		bench.parser = node.Value("parser");
		if (bench.id.empty() || bench.parser.empty()) {
			*error = suite->name + ": every bench needs an id and a parser";
			return false;
		}
		std::string timeout = node.Value("timeout_s", "300");
		bench.timeoutS = ParsePositive(timeout);
		if (bench.timeoutS < 0) {
			*error = suite->name + "/" + bench.id + ": bad timeout_s";
			return false;
		}
		std::string gate = node.Value("gate", "no");
		bench.processes = ParsePositive(node.Value("processes", "1"));
		if ((gate != "yes" && gate != "no") || bench.processes < 0) {
			*error = suite->name + "/" + bench.id + ": gate must be yes or no, processes > 0";
			return false;
		}
		bench.gate = gate == "yes";
		std::string parallel = node.Value("parallel", "1");
		bench.parallel = parallel == "ncpu" ? 0 : ParsePositive(parallel);
		if (bench.parallel < 0) {
			*error = suite->name + "/" + bench.id + ": parallel must be a number > 0 or ncpu";
			return false;
		}
		if (const SettingsNode* needs = node.Find("requires"))
			bench.requiredCaps = needs->values;
		std::string httpd = node.Value("httpd", "no"), memory = node.Value("memory", "no");
		if ((httpd != "yes" && httpd != "no") || (memory != "yes" && memory != "no")) {
			*error = suite->name + "/" + bench.id + ": httpd and memory must be yes or no";
			return false;
		}
		bench.httpd = httpd == "yes";
		bench.memory = memory == "yes";
		for (const SettingsNode& child : node.children) {
			if (std::find(tiers.begin(), tiers.end(), child.name) == tiers.end())
				continue;
			TierSpec tier;
			tier.reps = ParsePositive(child.Value("reps"));
			tier.command = child.Value("command");
			if (tier.reps < 0 || tier.command.empty()) {
				*error = suite->name + "/" + bench.id + "/" + child.name
					+ ": needs reps > 0 and a command";
				return false;
			}
			bench.tiers[child.name] = tier;
		}
		suite->benches.push_back(bench);
	}
	if (suite->benches.empty()) {
		*error = suite->name + ": no bench";
		return false;
	}
	return true;
}

}	// namespace rb
