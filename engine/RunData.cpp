/**
 * @file RunData.cpp
 * @brief Reading schema-2 run directories and schema-1 shell-harness imports.
 */
#include "RunData.h"

#include "FileUtil.h"
#include "Json.h"
#include "KitInfo.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace rb {

namespace {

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


std::string
Trimmed(const std::string& text)
{
	size_t start = text.find_first_not_of(" \t\r\n");
	if (start == std::string::npos)
		return std::string();
	return text.substr(start, text.find_last_not_of(" \t\r\n") - start + 1);
}


std::vector<std::string>
StringArray(const JsonValue* value)
{
	std::vector<std::string> items;
	if (value == nullptr || value->type != JsonValue::Type::kArray)
		return items;
	for (const JsonValue& item : value->array) {
		if (item.type == JsonValue::Type::kString)
			items.push_back(item.string);
	}
	return items;
}


/** @brief Reads results.jsonl rows; schema 1 rows use "group" as the suite. */
bool
ReadRows(const std::string& path, const LoadOptions& options, RunData* run,
	std::string* error)
{
	std::string text;
	if (!ReadFile(path, &text)) {
		*error = path + ": cannot be read";
		return false;
	}
	int number = 0;
	for (const std::string& line : Lines(text)) {
		number++;
		if (Trimmed(line).empty())
			continue;
		JsonValue value;
		std::string parseError;
		if (!ParseJson(line, &value, &parseError)
			|| value.type != JsonValue::Type::kObject) {
			*error = path + ":" + std::to_string(number) + ": " + parseError;
			return false;
		}
		ResultRow row;
		row.suite = value.String("suite", value.String("group"));
		row.bench = value.String("bench");
		row.metric = value.String("metric");
		row.unit = value.String("unit");
		row.better = value.String("better");
		row.klass = value.String("class");
		row.rep = static_cast<int>(value.Number("rep", 0));
		row.attempt = static_cast<int>(value.Number("attempt", 1));
		row.flags = StringArray(value.Get("flags"));
		const JsonValue* v = value.Get("value");
		if (v != nullptr && v->type == JsonValue::Type::kNumber) {
			row.hasValue = true;
			row.value = v->number;
		}
		if (run->schema == 1) {
			// The harness ran the exact gate in its own group.
			if (row.suite == "gate")
				row.suite = "draw";
			row.klass = "info";
			if (options.suites != nullptr) {
				for (const SuiteSpec& suite : *options.suites) {
					if (suite.name == row.suite)
						row.klass = suite.ClassOf(row.metric);
				}
			}
		}
		run->rows.push_back(row);
	}
	return true;
}


bool
LoadSchema2(const std::string& dir, const LoadOptions& options, RunData* run,
	std::string* error)
{
	std::string text, parseError;
	JsonValue json;
	if (!ReadFile(dir + "/run.json", &text) || !ParseJson(text, &json, &parseError)) {
		*error = dir + "/run.json: " + (parseError.empty() ? "cannot be read" : parseError);
		return false;
	}
	run->schema = 2;
	run->id = json.String("run");
	run->machine = json.String("machine");
	run->arch = json.String("arch");
	run->env = json.String("env");
	run->frontend = json.String("frontend");
	run->tier = json.String("tier");
	run->label = json.String("label");
	run->appVersion = json.String("app_version");
	run->campaign = json.String("campaign");
	run->side = json.String("side");
	run->block = static_cast<int>(json.Number("block", 0));
	run->kitId = json.String("kit_id");
	run->done = json.String("done");
	run->uptimeUs = static_cast<int64_t>(json.Number("uptime_us_at_start", -1));
	run->quirks = StringArray(json.Get("quirks"));
	run->runFlags = StringArray(json.Get("flags"));
	if (const JsonValue* clock = json.Get("clock"))
		run->clockChecked = clock->String("status") == "ntp-checked";
	if (const JsonValue* suites = json.Get("suites")) {
		for (const JsonValue& suite : suites->array) {
			run->suiteKit[suite.String("name")] = suite.String("suite_kit");
			run->suiteVersion[suite.String("name")]
				= static_cast<int>(suite.Number("version", 0));
		}
	}
	if (const JsonValue* helpers = json.Get("helpers")) {
		run->suiteKit["sentinel"] = helpers->String("rb_sentinel");
		run->suiteVersion["sentinel"] = 1;
	}
	if (const JsonValue* detect = json.Get("detect")) {
		run->cpuModel = detect->String("cpu.model");
		run->cpuCount = detect->String("cpu.count");
		run->ramMib = detect->String("ram.mib");
		run->osBuild = detect->String("os.version");
		run->hypervisor = detect->String("env.hypervisor");
		std::string acceleration = detect->String("settings.acceleration");
		run->acceleration = acceleration == "-" ? "" : acceleration;
		for (const auto& member : detect->object) {
			if (member.first.compare(0, 9, "identity.") == 0)
				run->identity[member.first.substr(9)] = member.second.string;
		}
	}
	// Overlay runs: the libraries the children really mapped are part of the
	// identity (SPEC §7.4 overlay_libs), on both sides.
	run->mode = json.String("mode", "image");
	if (const JsonValue* browser = json.Get("browser"))
		run->browser = browser->String("fingerprint");
	if (const JsonValue* overlay = json.Get("overlay")) {
		if (const JsonValue* libraries = overlay->Get("libraries")) {
			for (const JsonValue& library : libraries->array) {
				if (!library.String("sha256").empty())
					run->identity["overlay:" + library.String("name")] = library.String("sha256");
			}
		}
	}
	return ReadRows(dir + "/results.jsonl", options, run, error);
}


bool
LoadSchema1(const std::string& dir, const LoadOptions& options, RunData* run,
	std::string* error)
{
	run->schema = 1;
	size_t slash = dir.find_last_not_of('/');
	std::string trimmed = dir.substr(0, slash + 1);
	run->id = trimmed.substr(trimmed.rfind('/') + 1);
	run->machine = options.legacyMachine;
	run->env = options.legacyEnv.empty() ? "undeclared" : options.legacyEnv;
	if (options.legacyEnv.empty())
		run->runFlags.push_back("ENV_UNDECLARED");
	// The harness had no clock check (SPEC §6.2: CLOCK_UNCHECKED).
	run->runFlags.push_back("CLOCK_UNCHECKED");
	run->frontend = "shell-harness";
	run->appVersion = "shell harness (schema 1)";
	size_t dash = run->id.find('-');
	run->label = dash == std::string::npos ? run->id : run->id.substr(dash + 1);
	run->cpuModel = "unknown";

	std::string text;
	ReadFile(dir + "/state/mode.txt", &text);
	run->tier = Trimmed(text);
	ReadFile(dir + "/DONE", &text);
	run->done = Trimmed(text);

	// uname -a: "Haiku <node> <release> <hrev...> <date> <machine> <machine> Haiku";
	// only the hrev word and the architecture are kept, not the node name.
	ReadFile(dir + "/state/uname.txt", &text);
	std::istringstream words(text);
	std::string word;
	while (words >> word) {
		if (word.compare(0, 4, "hrev") == 0 && run->osBuild.empty())
			run->osBuild = word;
		if (word == "arm64" || word == "x86_64" || word == "x86" || word == "riscv64"
			|| word == "ppc")
			run->arch = word;
	}
	// sysinfo: "<n> <cpu model text>" after the kernel line, "(used/max  U / M)" bytes.
	ReadFile(dir + "/state/sysinfo.txt", &text);
	for (const std::string& line : Lines(text)) {
		if (run->cpuCount.empty() && !line.empty() && isdigit(static_cast<unsigned char>(line[0]))
			&& line.find(' ') != std::string::npos)
			run->cpuCount = line.substr(0, line.find(' '));
		size_t used = line.find("(used/max");
		size_t slashPos = line.find(" / ", used);
		if (run->ramMib.empty() && used != std::string::npos && slashPos != std::string::npos
			&& line.find("bytes") != std::string::npos) {
			long long bytes = atoll(line.c_str() + slashPos + 3);
			run->ramMib = std::to_string(bytes / (1024 * 1024));
		}
	}
	ReadFile(dir + "/state/hashes.txt", &text);
	for (const std::string& line : Lines(text)) {
		std::istringstream fields(line);
		std::string hash, path;
		if (fields >> hash >> path && hash.size() == 64)
			run->identity[path] = hash;
	}
	std::string kit;
	if (ReadFile(dir + "/state/kit.sha256", &kit)) {
		run->kitId = KitId(kit);
		if (options.suites != nullptr) {
			for (const SuiteSpec& suite : *options.suites) {
				std::vector<std::string> missing;
				std::string id = SuiteKitId(kit, suite.kitItems, &missing);
				run->suiteKit[suite.name] = id.empty() ? "incomplete" : id;
				run->suiteVersion[suite.name] = HarnessSuiteVersion(suite.name);
			}
		}
	}
	run->suiteKit["sentinel"] = "openssl";
	return ReadRows(dir + "/results.jsonl", options, run, error);
}

}	// namespace


int
HarnessSuiteVersion(const std::string& suite)
{
	// What the Pi shell harness ran, fixed here and never read from the current
	// manifests: kernel, cpu and draw v1 used the commands and parsing of the v1
	// manifests; compile v1 timed cc_sqlite with the harness's `time` wrapper
	// (manifest v2 uses engine timing). Unknown suites get 0, which matches no
	// manifest version.
	static const std::map<std::string, int> versions = {
		{"kernel", 1}, {"cpu", 1}, {"draw", 1}, {"compile", 1}};
	auto found = versions.find(suite);
	return found == versions.end() ? 0 : found->second;
}


bool
ResultRow::HasFlag(const std::string& flag) const
{
	return std::find(flags.begin(), flags.end(), flag) != flags.end();
}


bool
ResultRow::HasFlagPrefix(const std::string& prefix) const
{
	for (const std::string& flag : flags) {
		if (flag.compare(0, prefix.size(), prefix) == 0)
			return true;
	}
	return false;
}


bool
LoadRun(const std::string& dir, const LoadOptions& options, RunData* run,
	std::string* error)
{
	*run = RunData();
	run->dir = dir;
	std::string probe;
	if (ReadFile(dir + "/run.json", &probe))
		return LoadSchema2(dir, options, run, error);
	if (ReadFile(dir + "/results.jsonl", &probe) && ReadFile(dir + "/state/mode.txt", &probe))
		return LoadSchema1(dir, options, run, error);
	*error = dir + ": not a run directory (no run.json, no results.jsonl + state/mode.txt)";
	return false;
}

}	// namespace rb
