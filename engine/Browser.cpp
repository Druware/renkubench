/**
 * @file Browser.cpp
 * @brief Browser suite sections, scoring and fingerprint (see Browser.h).
 */
#include "Browser.h"

#include "Json.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>


namespace rb {

namespace {

const char kSectionPrefix[] = "==== ";


std::vector<std::string>
SplitLines(const std::string& text)
{
	std::vector<std::string> lines;
	std::istringstream stream(text);
	std::string line;
	while (std::getline(stream, line))
		lines.push_back(line);
	return lines;
}


/** @brief True if the log has a "MISSING <path>" line (rb_httpd's 404, SPEC §5.4.6). */
bool
HasMissing(const std::map<std::string, std::string>& sections)
{
	auto log = sections.find("log");
	if (log == sections.end())
		return false;
	for (const std::string& line : SplitLines(log->second)) {
		std::istringstream words(line);
		std::string time, word;
		if (words >> time >> word && word == "MISSING")
			return true;
	}
	return false;
}


/** @brief committed_mb and peak_committed_mb from the memory section, if sampled. */
void
AddMemory(const std::map<std::string, std::string>& sections, std::vector<Measurement>* rows)
{
	auto memory = sections.find("memory");
	if (memory == sections.end() || rows->empty())
		return;
	long long samples = 0, last = -1, peak = -1;
	std::istringstream words(memory->second);
	std::string word;
	while (words >> word) {
		size_t equals = word.find('=');
		if (equals == std::string::npos)
			continue;
		std::string key = word.substr(0, equals);
		long long value = atoll(word.c_str() + equals + 1);
		if (key == "samples")
			samples = value;
		else if (key == "last_bytes")
			last = value;
		else if (key == "peak_bytes")
			peak = value;
	}
	if (samples <= 0 || last < 0 || peak < 0)
		return;
	rows->push_back({"committed_mb", last / 1048576.0, "MB", "lower"});
	rows->push_back({"peak_committed_mb", peak / 1048576.0, "MB", "lower"});
}


double
Median(std::vector<double> values)
{
	std::sort(values.begin(), values.end());
	size_t n = values.size();
	return n % 2 == 1 ? values[n / 2] : (values[n / 2 - 1] + values[n / 2]) / 2;
}

}	// namespace


std::string
BrowserSectionHeader(const std::string& name)
{
	return kSectionPrefix + name + "\n";
}


std::map<std::string, std::string>
BrowserSections(const std::string& text)
{
	std::map<std::string, std::string> sections;
	std::string current;
	size_t start = 0;
	while (start < text.size()) {
		size_t end = text.find('\n', start);
		size_t next = end == std::string::npos ? text.size() : end + 1;
		std::string line = text.substr(start, next - start);
		if (line.compare(0, sizeof(kSectionPrefix) - 1, kSectionPrefix) == 0) {
			current = line.substr(sizeof(kSectionPrefix) - 1);
			while (!current.empty() && (current.back() == '\n' || current.back() == '\r'))
				current.pop_back();
			sections[current];
		} else
			sections[current] += line;
		start = next;
	}
	return sections;
}


std::vector<Measurement>
ParseSpeedometer(const std::string& text)
{
	std::map<std::string, std::string> sections = BrowserSections(text);
	if (HasMissing(sections))
		return {};
	// score.py: RESULTJSON\[(\d+)\] (.*)$ per line, chunks joined in index order.
	std::map<int, std::string> chunks;
	for (const std::string& line : SplitLines(sections["log"])) {
		size_t at = line.find("RESULTJSON[");
		if (at == std::string::npos)
			continue;
		size_t digits = at + 11, close = line.find("] ", digits);
		if (close == std::string::npos || close == digits
			|| line.find_first_not_of("0123456789", digits) != close)
			continue;
		chunks[atoi(line.c_str() + digits)] = line.substr(close + 2);
	}
	if (chunks.empty())
		return {};
	std::string joined;
	for (const auto& chunk : chunks)
		joined += chunk.second;
	// The chunks form a JSON string whose content is the results JSON (score.py's
	// json.loads(json.loads(...))).
	JsonValue outer, results;
	std::string error;
	if (!ParseJson(joined, &outer, &error) || outer.type != JsonValue::Type::kString
		|| !ParseJson(outer.string, &results, &error))
		return {};
	const JsonValue* score = results.Get("Score");
	if (score == nullptr || score->Get("mean") == nullptr)
		return {};
	std::vector<Measurement> rows;
	rows.push_back({"score", score->Number("mean"), "runs/min", "higher"});
	if (score->Get("delta") != nullptr)
		rows.push_back({"score_delta", score->Number("delta"), "runs/min", "lower"});
	std::map<int, double> iterations;
	for (const auto& member : results.object) {
		const std::string& name = member.first;
		if (name.compare(0, 10, "Iteration-") != 0 || name.size() < 17
			|| name.compare(name.size() - 6, 6, "-Total") != 0)
			continue;
		std::string number = name.substr(10, name.size() - 16);
		if (number.empty() || number.find_first_not_of("0123456789") != std::string::npos
			|| member.second.Get("mean") == nullptr)
			continue;
		iterations[atoi(number.c_str())] = member.second.Number("mean");
	}
	for (const auto& iteration : iterations) {
		rows.push_back({"iter_" + std::to_string(iteration.first) + "_total_ms",
			iteration.second, "ms", "lower"});
	}
	AddMemory(sections, &rows);
	return rows;
}


std::vector<Measurement>
ParseJetStream(const std::string& text)
{
	std::map<std::string, std::string> sections = BrowserSections(text);
	if (HasMissing(sections))
		return {};
	// jsscore.py: d["JetStream2.0"]["tests"][name]["metrics"]["Score"]["current"][0].
	JsonValue report;
	std::string error;
	if (!ParseJson(sections["report"], &report, &error))
		return {};
	const JsonValue* root = report.Get("JetStream2.0");
	const JsonValue* tests = root != nullptr ? root->Get("tests") : nullptr;
	if (tests == nullptr || tests->object.empty())
		return {};
	std::vector<Measurement> perTest;
	double logSum = 0;
	for (const auto& test : tests->object) {
		const JsonValue* metrics = test.second.Get("metrics");
		const JsonValue* score = metrics != nullptr ? metrics->Get("Score") : nullptr;
		const JsonValue* current = score != nullptr ? score->Get("current") : nullptr;
		if (current == nullptr || current->array.empty()
			|| current->array[0].type != JsonValue::Type::kNumber
			|| !(current->array[0].number > 0))
			return {};	// jsscore.py fails on a missing or non-positive score
		double value = current->array[0].number;
		logSum += std::log(value);
		perTest.push_back({test.first + "_score", value, "score", "higher"});
	}
	std::vector<Measurement> rows;
	rows.push_back({"score", std::exp(logSum / perTest.size()), "score", "higher"});
	rows.push_back({"tests", static_cast<double>(perTest.size()), "tests", "higher"});
	rows.insert(rows.end(), perTest.begin(), perTest.end());
	AddMemory(sections, &rows);
	return rows;
}


std::vector<Measurement>
ParseScroll(const std::string& text)
{
	std::map<std::string, std::string> sections = BrowserSections(text);
	if (HasMissing(sections))
		return {};
	// "DONE frames=<n>&ms=<n>&worst=<n>" (the last one counts, as bench-a.sh's tail -1).
	std::map<std::string, double> values;
	for (const std::string& line : SplitLines(sections["log"])) {
		size_t at = line.find(" DONE ");
		if (at == std::string::npos)
			continue;
		std::map<std::string, double> found;
		std::istringstream fields(line.substr(at + 6));
		std::string field;
		while (std::getline(fields, field, '&')) {
			size_t equals = field.find('=');
			if (equals == std::string::npos)
				continue;
			char* end = nullptr;
			std::string number = field.substr(equals + 1);
			double value = strtod(number.c_str(), &end);
			if (end != number.c_str() && *end == '\0')
				found[field.substr(0, equals)] = value;
		}
		if (found.count("frames") == 1 && found.count("ms") == 1 && found.count("worst") == 1)
			values = found;
	}
	if (values.empty())
		return {};
	std::vector<Measurement> rows = {
		{"frames", values["frames"], "frames", "higher"},
		{"worst_frame_ms", values["worst"], "ms", "lower"},
		{"duration_ms", values["ms"], "ms", "lower"},
	};
	AddMemory(sections, &rows);
	return rows;
}


std::vector<Measurement>
ParsePageload(const std::string& text)
{
	std::map<std::string, std::string> sections = BrowserSections(text);
	if (HasMissing(sections))
		return {};
	// "PAGELOAD <page> <load index> <ms>" lines, complete only with "PAGELOAD-END <n>".
	std::map<std::string, std::map<int, double>> loads;
	bool end = false;
	size_t count = 0;
	for (const std::string& line : SplitLines(sections["log"])) {
		size_t at = line.find("PAGELOAD");
		if (at == std::string::npos)
			continue;
		std::istringstream words(line.substr(at));
		std::string tag, page;
		int index;
		double ms;
		if (words >> tag && tag == "PAGELOAD-END") {
			size_t announced;
			end = static_cast<bool>(words >> announced) && announced == count;
		} else if (tag == "PAGELOAD" && words >> page >> index >> ms) {
			loads[page][index] = ms;
			count++;
		}
	}
	if (!end || loads.empty())
		return {};
	std::vector<Measurement> rows;
	for (const auto& page : loads) {
		std::vector<double> later;
		for (const auto& load : page.second) {
			if (load.first > 0)
				later.push_back(load.second);
		}
		auto first = page.second.find(0);
		if (later.empty() && first != page.second.end())
			later.push_back(first->second);
		rows.push_back({page.first + "_ms", Median(later), "ms", "lower"});
		if (first != page.second.end())
			rows.push_back({page.first + "_first_ms", first->second, "ms", "lower"});
	}
	AddMemory(sections, &rows);
	return rows;
}


std::string
BrowserJit(const std::string& arch)
{
	// haikuwebkit recipe: arm64 and riscv64 build JavaScriptCore with the C loop
	// interpreter and no JIT; x86_64 has the JIT.
	return arch == "x86_64" ? "jit" : "cloop";
}


std::string
BrowserFingerprint(const std::string& arch, std::vector<std::string> jscEnv)
{
	std::sort(jscEnv.begin(), jscEnv.end());
	std::string env;
	for (const std::string& option : jscEnv)
		env += (env.empty() ? "" : " ") + option;
	return "engine=webkitlegacy jit=" + BrowserJit(arch) + " jsc_env="
		+ (env.empty() ? "-" : env) + " served_from=rb_httpd-loopback";
}


std::vector<std::string>
JscEnvironment(const std::string& text, std::vector<std::string>* bad)
{
	std::vector<std::string> options;
	std::istringstream words(text);
	std::string word;
	while (words >> word) {
		size_t equals = word.find('=');
		if (word.compare(0, 4, "JSC_") == 0 && equals != std::string::npos && equals > 4
			&& equals + 1 < word.size())
			options.push_back(word);
		else if (bad != nullptr)
			bad->push_back(word);
	}
	return options;
}

}	// namespace rb
