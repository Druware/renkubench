/**
 * @file Parsers.cpp
 * @brief Parsers for the kernel suite and the sentinel.
 *
 * Same matching rules as parse.py (build-arm64/rpi4/bench/tools/parse.py):
 * line-anchored where parse.py used re.M with "^", anywhere otherwise.
 */
#include "Parsers.h"

#include "Browser.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>

namespace rb {

namespace {

std::vector<std::string>
Lines(const std::string& text)
{
	std::vector<std::string> lines;
	std::istringstream stream(text);
	std::string line;
	while (std::getline(stream, line)) {
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		lines.push_back(line);
	}
	return lines;
}


/**
 * @brief Reads a number at @p start; digits, '.', and a leading '-' if
 *        @p allowSign. Requires at least one digit; rejects non-finite values.
 */
bool
NumberAt(const std::string& text, size_t start, bool allowSign, double* value,
	size_t* end = nullptr)
{
	size_t pos = start;
	if (allowSign && pos < text.size() && text[pos] == '-')
		pos++;
	size_t digitsStart = pos;
	bool digit = false;
	while (pos < text.size() && (isdigit(static_cast<unsigned char>(text[pos]))
			|| text[pos] == '.')) {
		digit = digit || isdigit(static_cast<unsigned char>(text[pos]));
		pos++;
	}
	if (!digit || pos == digitsStart)
		return false;
	double parsed = strtod(text.substr(start, pos - start).c_str(), nullptr);
	if (!std::isfinite(parsed))
		return false;
	*value = parsed;
	if (end != nullptr)
		*end = pos;
	return true;
}


/** @brief Integer digits only (parse.py's \d+), at @p start. */
bool
IntegerAt(const std::string& text, size_t start, double* value, size_t* end)
{
	size_t pos = start;
	while (pos < text.size() && isdigit(static_cast<unsigned char>(text[pos])))
		pos++;
	if (pos == start)
		return false;
	*value = strtod(text.substr(start, pos - start).c_str(), nullptr);
	*end = pos;
	return true;
}


std::vector<Measurement>
ParseSyscallTime(const std::string& text)
{
	// "([\d.]+) usecs/syscall", anywhere: the number directly before the suffix.
	size_t suffix = text.find(" usecs/syscall");
	if (suffix == std::string::npos)
		return {};
	size_t start = suffix;
	while (start > 0 && (isdigit(static_cast<unsigned char>(text[start - 1]))
			|| text[start - 1] == '.'))
		start--;
	double value;
	if (start == suffix || !NumberAt(text, start, false, &value))
		return {};
	return {{"us_per_syscall", value, "us", "lower"}};
}


std::vector<Measurement>
ParseSyscallbench(const std::string& text)
{
	std::vector<Measurement> rows;
	for (const char* what : {"overhead", "libcall", "syscall"}) {
		std::string prefix = std::string(what) + " time: ";
		for (const std::string& line : Lines(text)) {
			if (line.compare(0, prefix.size(), prefix) != 0)
				continue;
			double value;
			size_t end;
			size_t start = prefix.size();
			bool negative = start < line.size() && line[start] == '-';
			if (IntegerAt(line, start + (negative ? 1 : 0), &value, &end)
				&& line.compare(end, 12, " nanoseconds") == 0) {
				rows.push_back({std::string(what) + "_ns", negative ? -value : value,
					"ns", "lower"});
				break;
			}
		}
	}
	return rows;
}


std::vector<Measurement>
ParseCtxbench(const std::string& text)
{
	std::vector<Measurement> rows;
	for (const char* what : {"min", "mean", "max"}) {
		std::string prefix = std::string(what) + " latency: ";
		for (const std::string& line : Lines(text)) {
			double value;
			if (line.compare(0, prefix.size(), prefix) == 0
				&& NumberAt(line, prefix.size(), false, &value)) {
				rows.push_back({std::string(what) + "_latency_us", value, "us", "lower"});
				break;
			}
		}
	}
	return rows;
}


/** @brief First "<prefix>N microseconds" anywhere in @p text. */
bool
FindMicroseconds(const std::string& text, const char* prefix, double* value)
{
	size_t pos = 0;
	size_t prefixLength = strlen(prefix);
	while ((pos = text.find(prefix, pos)) != std::string::npos) {
		size_t end;
		if (IntegerAt(text, pos + prefixLength, value, &end)
			&& text.compare(end, 13, " microseconds") == 0)
			return true;
		pos += prefixLength;
	}
	return false;
}


std::vector<Measurement>
ParseFork(const std::string& text)
{
	double value;
	if (!FindMicroseconds(text, "Time: ", &value))
		return {};
	return {{"us_per_fork", value, "us", "lower"}};
}


std::vector<Measurement>
ParseExec(const std::string& text)
{
	double value;
	if (!FindMicroseconds(text, "time: ", &value))
		return {};
	return {{"us_per_exec", value, "us", "lower"}};
}


std::vector<Measurement>
ParseSentinel(const std::string& text)
{
	// rb_sentinel: "sentinel mbps=<X> bytes=<N> seconds=<S> threads=<T>"; the last line counts.
	std::vector<Measurement> rows;
	for (const std::string& line : Lines(text)) {
		if (line.compare(0, 9, "sentinel ") != 0)
			continue;
		size_t key = line.find(" mbps=");
		double value;
		if (key != std::string::npos && NumberAt(line, key + 6, false, &value))
			rows = {{"sha256_16k_mbps", value, "MB/s", "higher"}};
	}
	return rows;
}


// ---- helpers for the parse.py ports below ----

/** @brief Thrown where parse.py's float()/int()/dict lookup would raise. */
struct ParseFailure {};


/**
 * @brief Python float() of a [\d.]+ token: digits with at most one '.', at
 *        least one digit. Throws ParseFailure otherwise.
 */
double
StrictFloat(const std::string& token)
{
	int dots = 0, digits = 0;
	for (char c : token) {
		if (c == '.')
			dots++;
		else if (isdigit(static_cast<unsigned char>(c)))
			digits++;
		else
			throw ParseFailure();
	}
	if (dots > 1 || digits == 0)
		throw ParseFailure();
	return strtod(token.c_str(), nullptr);
}


/** @brief parse.py _num(): float or "no value" (false) for non-finite/invalid text. */
bool
LooseFloat(const std::string& token, double* value)
{
	char* end = nullptr;
	errno = 0;
	double parsed = strtod(token.c_str(), &end);
	if (token.empty() || end != token.c_str() + token.size() || !std::isfinite(parsed))
		return false;
	*value = parsed;
	return true;
}


std::vector<std::string>
Split(const std::string& text)
{
	std::vector<std::string> words;
	std::istringstream stream(text);
	std::string word;
	while (stream >> word)
		words.push_back(word);
	return words;
}


std::string
Strip(const std::string& text)
{
	size_t start = text.find_first_not_of(" \t\r\n\f\v");
	if (start == std::string::npos)
		return std::string();
	size_t end = text.find_last_not_of(" \t\r\n\f\v");
	return text.substr(start, end - start + 1);
}


/** @brief parse.py _slug(): runs of whitespace -> '_' after strip(). */
std::string
Slug(const std::string& text)
{
	std::string slug;
	bool space = false;
	for (char c : Strip(text)) {
		if (isspace(static_cast<unsigned char>(c))) {
			space = true;
			continue;
		}
		if (space)
			slug += '_';
		space = false;
		slug += c;
	}
	return slug;
}


/** @brief parse.py _size_label(). */
std::string
SizeLabel(long long size)
{
	if (size >= (1LL << 20) && size % (1LL << 20) == 0)
		return std::to_string(size >> 20) + "MiB";
	if (size >= (1LL << 10) && size % (1LL << 10) == 0)
		return std::to_string(size >> 10) + "KiB";
	return std::to_string(size) + "B";
}


/** @brief True if @p c is the [\d.] class. */
bool
IsNumberChar(char c)
{
	return isdigit(static_cast<unsigned char>(c)) || c == '.';
}


std::vector<Measurement>
ParseOpenssl(const std::string& text)
{
	// Last line "sha256 <n>k" (after strip), in 1000 bytes/s.
	std::vector<Measurement> rows;
	for (const std::string& raw : Lines(text)) {
		std::string line = Strip(raw);
		if (line.compare(0, 6, "sha256") != 0 || line.size() < 8
			|| !isspace(static_cast<unsigned char>(line[6])) || line.back() != 'k')
			continue;
		std::string number = Strip(line.substr(6, line.size() - 7));
		bool ok = !number.empty();
		for (char c : number)
			ok = ok && IsNumberChar(c);
		if (ok)
			rows = {{"sha256_16k_mbps", StrictFloat(number) / 1000.0, "MB/s", "higher"}};
	}
	return rows;
}


std::vector<Measurement>
Parse7z(const std::string& text)
{
	std::vector<Measurement> rows;
	for (const std::string& line : Lines(text)) {
		if (line.compare(0, 4, "Avr:") == 0 && line.find('|') != std::string::npos) {
			size_t bar = line.find('|', 4);
			std::vector<std::string> left = Split(line.substr(4, bar - 4));
			std::vector<std::string> right = Split(line.substr(bar + 1));
			if (left.empty() || right.empty())
				throw ParseFailure();
			rows.push_back({"compress_mips", StrictFloat(left.back()), "MIPS", "higher"});
			rows.push_back({"decompress_mips", StrictFloat(right.back()), "MIPS", "higher"});
		} else if (line.compare(0, 4, "Tot:") == 0) {
			std::vector<std::string> words = Split(line);
			rows.push_back({"total_mips", StrictFloat(words.back()), "MIPS", "higher"});
		}
	}
	return rows;
}


std::vector<Measurement>
ParseMemspeed(const std::string& text)
{
	std::map<std::pair<std::string, long long>, double> found;
	std::string section;
	for (const std::string& line : Lines(text)) {
		if (line.find("MEMORY WRITE") != std::string::npos)
			section = "write";
		else if (line.find("MEMORY READ") != std::string::npos)
			section = "read";
		// ^size =\s*(\d+) bytes:\s*([^\s]+) MB/s
		if (line.compare(0, 6, "size =") != 0 || section.empty())
			continue;
		size_t pos = 6;
		while (pos < line.size() && isspace(static_cast<unsigned char>(line[pos])))
			pos++;
		size_t digits = pos;
		while (pos < line.size() && isdigit(static_cast<unsigned char>(line[pos])))
			pos++;
		if (pos == digits || line.compare(pos, 7, " bytes:") != 0)
			continue;
		long long size = atoll(line.substr(digits, pos - digits).c_str());
		pos += 7;
		while (pos < line.size() && isspace(static_cast<unsigned char>(line[pos])))
			pos++;
		size_t valueEnd = pos;
		while (valueEnd < line.size() && !isspace(static_cast<unsigned char>(line[valueEnd])))
			valueEnd++;
		if (valueEnd == pos || line.compare(valueEnd, 5, " MB/s") != 0)
			continue;
		double value;
		if (LooseFloat(line.substr(pos, valueEnd - pos), &value))
			found[std::make_pair(section, size)] = value;
	}
	if (found.empty())
		return {};
	long long largest = 0;
	for (const auto& entry : found)
		largest = std::max(largest, entry.first.second);
	std::vector<long long> sizes = {32768, 1048576};
	if (std::find(sizes.begin(), sizes.end(), largest) == sizes.end())
		sizes.push_back(largest);
	std::sort(sizes.begin(), sizes.end());
	std::vector<Measurement> rows;
	for (const char* name : {"write", "read"}) {
		for (long long size : sizes) {
			auto entry = found.find(std::make_pair(std::string(name), size));
			if (entry != found.end()) {
				rows.push_back({std::string(name) + "_" + SizeLabel(size), entry->second,
					"MB/s", "higher"});
			}
		}
	}
	return rows;
}


std::vector<Measurement>
ParseLibroot(const std::string& text)
{
	std::vector<Measurement> rows;
	for (const std::string& line : Lines(text)) {
		std::vector<std::string> parts = Split(line);
		if (parts.empty() || line.find('=') == std::string::npos)
			continue;
		const std::string& name = parts[0];
		std::map<std::string, std::string> kv;
		for (size_t i = 1; i < parts.size(); i++) {
			size_t equals = parts[i].find('=');
			if (equals != std::string::npos)
				kv[parts[i].substr(0, equals)] = parts[i].substr(equals + 1);
		}
		auto get = [&kv](const char* key) {
			auto found = kv.find(key);
			if (found == kv.end())
				throw ParseFailure();
			return found->second;
		};
		if (name == "malloc") {
			std::string base = "malloc_" + get("size") + "B_t" + get("threads");
			rows.push_back({base + "_mops", StrictFloat(get("mops")), "Mops/s", "higher"});
			rows.push_back({base + "_ns", StrictFloat(get("ns_op")), "ns", "lower"});
		} else if (name == "realloc") {
			rows.push_back({"realloc_grow_ns", StrictFloat(get("ns_op")), "ns", "lower"});
		} else if (kv.count("gbps") != 0) {
			std::string size = get("size");
			for (char c : size) {
				if (!isdigit(static_cast<unsigned char>(c)))
					throw ParseFailure();
			}
			std::string base = name + "_" + SizeLabel(atoll(size.c_str()));
			rows.push_back({base + "_gbps", StrictFloat(get("gbps")), "GB/s", "higher"});
			rows.push_back({base + "_ns", StrictFloat(get("ns_op")), "ns", "lower"});
		}
	}
	return rows;
}


/** @brief "^<prefix>([\d.]+)" on any line: the number after @p prefix. */
bool
LineNumber(const std::string& text, const std::string& prefix, std::string* number,
	std::string* rest = nullptr)
{
	for (const std::string& line : Lines(text)) {
		if (line.compare(0, prefix.size(), prefix) != 0)
			continue;
		size_t end = prefix.size();
		while (end < line.size() && IsNumberChar(line[end]))
			end++;
		if (end == prefix.size())
			continue;
		*number = line.substr(prefix.size(), end - prefix.size());
		if (rest != nullptr)
			*rest = line.substr(end);
		return true;
	}
	return false;
}


std::vector<Measurement>
ParseBenchmark(const std::string& text)
{
	std::vector<Measurement> rows;
	std::string number, rest;
	if (LineNumber(text, "Lines per second: ", &number))
		rows.push_back({"lines_per_s", StrictFloat(number), "lines/s", "higher"});
	if (LineNumber(text, "Glyphs per second: ", &number))
		rows.push_back({"glyphs_per_s", StrictFloat(number), "glyphs/s", "higher"});
	for (const std::string& line : Lines(text)) {
		std::string value, tail;
		if (LineNumber(line, "Average time between iterations: ", &value, &tail)
			&& tail.compare(0, 8, " seconds") == 0) {
			rows.push_back({"avg_iteration_ms", StrictFloat(value) * 1000.0, "ms", "lower"});
			break;
		}
	}
	return rows;
}


std::vector<Measurement>
ParseAlpha(const std::string& text)
{
	// ^(\S+)\s+(.+?)\s+([\d.]+) us/op\s*$ per line; minimum per row over all runs.
	std::vector<Measurement> rows;
	for (const std::string& raw : Lines(text)) {
		size_t last = raw.find_last_not_of(" \t\r\n\f\v");
		if (last == std::string::npos)
			continue;
		std::string line = raw.substr(0, last + 1);
		if (line.size() < 6 || line.compare(line.size() - 6, 6, " us/op") != 0)
			continue;
		std::string body = line.substr(0, line.size() - 6);
		size_t numberStart = body.size();
		while (numberStart > 0 && IsNumberChar(body[numberStart - 1]))
			numberStart--;
		if (numberStart == body.size() || numberStart == 0
			|| !isspace(static_cast<unsigned char>(body[numberStart - 1])))
			continue;
		if (body.empty() || isspace(static_cast<unsigned char>(body[0])))
			continue;
		size_t modeEnd = 0;
		while (modeEnd < body.size() && !isspace(static_cast<unsigned char>(body[modeEnd])))
			modeEnd++;
		size_t labelStart = modeEnd;
		while (labelStart < numberStart
			&& isspace(static_cast<unsigned char>(body[labelStart])))
			labelStart++;
		size_t labelEnd = numberStart;
		while (labelEnd > labelStart && isspace(static_cast<unsigned char>(body[labelEnd - 1])))
			labelEnd--;
		if (labelStart >= labelEnd || modeEnd == labelStart)
			continue;
		std::string metric = body.substr(0, modeEnd) + "/"
			+ Slug(body.substr(labelStart, labelEnd - labelStart));
		double value = StrictFloat(body.substr(numberStart));
		bool seen = false;
		for (Measurement& row : rows) {
			if (row.metric == metric) {
				row.value = std::min(row.value, value);
				seen = true;
			}
		}
		if (!seen)
			rows.push_back({metric, value, "us", "lower"});
	}
	return rows;
}


std::vector<Measurement>
ParseIpcbench(const std::string& text)
{
	// ^(.*): ([\d.]+) us\b -- greedy: the last such match in the line.
	std::vector<Measurement> rows;
	for (const std::string& line : Lines(text)) {
		size_t pos = line.size();
		while (pos > 0) {
			pos = line.rfind(": ", pos - 1);
			if (pos == std::string::npos)
				break;
			size_t end = pos + 2;
			while (end < line.size() && IsNumberChar(line[end]))
				end++;
			bool ok = end > pos + 2 && line.compare(end, 3, " us") == 0
				&& (end + 3 == line.size() || !(isalnum(static_cast<unsigned char>(line[end + 3]))
					|| line[end + 3] == '_'));
			if (ok) {
				// Drop "(...)" notes, non-greedy: \s*\(.*?\)
				std::string label = line.substr(0, pos), clean;
				for (size_t i = 0; i < label.size(); ) {
					size_t spaces = i;
					while (spaces < label.size() && isspace(static_cast<unsigned char>(label[spaces])))
						spaces++;
					if (spaces < label.size() && label[spaces] == '(') {
						size_t close = label.find(')', spaces);
						if (close != std::string::npos) {
							i = close + 1;
							continue;
						}
					}
					clean += label[i];
					i++;
				}
				rows.push_back({Slug(clean), StrictFloat(line.substr(pos + 2, end - pos - 2)),
					"us", "lower"});
				break;
			}
			if (pos == 0)
				break;
		}
	}
	return rows;
}


std::vector<Measurement>
ParseExact(const std::string& text)
{
	for (const std::string& line : Lines(text)) {
		bool pass = line.compare(0, 6, "PASS: ") == 0;
		if (!pass && line.compare(0, 6, "FAIL: ") != 0)
			continue;
		size_t pos = 6, start = 6;
		while (pos < line.size() && isdigit(static_cast<unsigned char>(line[pos])))
			pos++;
		if (pos == start || line.compare(pos, 4, " of ") != 0)
			continue;
		std::string differ = line.substr(start, pos - start);
		size_t total = pos + 4;
		pos = total;
		while (pos < line.size() && isdigit(static_cast<unsigned char>(line[pos])))
			pos++;
		if (pos == total || line.compare(pos, 13, " cases differ") != 0)
			continue;
		return {{"pass", pass ? 1.0 : 0.0, "bool", "higher"},
			{"cases_differ", strtod(differ.c_str(), nullptr), "cases", "lower"}};
	}
	return {};
}


std::vector<Measurement>
ParseTime(const std::string& text)
{
	// For real/user/sys: the last match of \bkey\s+(?:(\d+)m)?([\d.]+)s?
	std::vector<Measurement> rows;
	const char* keys[] = {"real", "user", "sys"};
	const char* names[] = {"wall_s", "user_s", "sys_s"};
	for (int k = 0; k < 3; k++) {
		std::string key = keys[k];
		bool found = false;
		std::string minutes, seconds;
		size_t pos = 0;
		while ((pos = text.find(key, pos)) != std::string::npos) {
			size_t at = pos;
			pos += key.size();
			if (at > 0 && (isalnum(static_cast<unsigned char>(text[at - 1])) || text[at - 1] == '_'))
				continue;
			size_t p = pos;
			while (p < text.size() && isspace(static_cast<unsigned char>(text[p])))
				p++;
			if (p == pos)
				continue;
			size_t d = p;
			while (d < text.size() && isdigit(static_cast<unsigned char>(text[d])))
				d++;
			std::string m;
			size_t s = p;
			if (d > p && d < text.size() && text[d] == 'm') {
				m = text.substr(p, d - p);
				s = d + 1;
			}
			size_t e = s;
			while (e < text.size() && IsNumberChar(text[e]))
				e++;
			if (e == s) {
				if (m.empty())
					continue;
				// (\d+)m matched but nothing after: the regex backtracks to no minutes.
				m.clear();
				s = p;
				e = d;
				if (e == s)
					continue;
			}
			found = true;
			minutes = m;
			seconds = text.substr(s, e - s);
			pos = e;
		}
		if (found) {
			double value = (minutes.empty() ? 0 : StrictFloat(minutes)) * 60
				+ StrictFloat(seconds);
			rows.push_back({names[k], value, "s", "lower"});
		}
	}
	return rows;
}


struct ParserEntry {
	const char* name;
	std::vector<Measurement> (*function)(const std::string&);
};

const ParserEntry kParsers[] = {
	{"syscall_time", ParseSyscallTime},
	{"syscallbench", ParseSyscallbench},
	{"ctxbench", ParseCtxbench},
	{"fork", ParseFork},
	{"exec", ParseExec},
	{"sentinel", ParseSentinel},
	{"openssl", ParseOpenssl},
	{"7z", Parse7z},
	{"memspeed", ParseMemspeed},
	{"libroot", ParseLibroot},
	{"benchmark", ParseBenchmark},
	{"alpha", ParseAlpha},
	{"ipcbench", ParseIpcbench},
	{"exact", ParseExact},
	{"time", ParseTime},
	{"speedometer", ParseSpeedometer},
	{"jetstream", ParseJetStream},
	{"scroll", ParseScroll},
	{"pageload", ParsePageload},
	{"wall", [](const std::string&) { return std::vector<Measurement>(); }},
};

}	// namespace


bool
HasParser(const std::string& name)
{
	for (const ParserEntry& entry : kParsers) {
		if (name == entry.name)
			return true;
	}
	return false;
}


std::vector<Measurement>
Parse(const std::string& name, const std::string& text)
{
	for (const ParserEntry& entry : kParsers) {
		if (name != entry.name)
			continue;
		try {
			return entry.function(text);
		} catch (const ParseFailure&) {
			return {};
		}
	}
	return {};
}


std::vector<Measurement>
WallMeasurements(int64_t durationUs, int64_t userUs, int64_t sysUs)
{
	return {{"wall_s", durationUs / 1e6, "s", "lower"}, {"user_s", userUs / 1e6, "s", "lower"},
		{"sys_s", sysUs / 1e6, "s", "lower"}};
}


std::vector<std::string>
ParserNames()
{
	std::vector<std::string> names;
	for (const ParserEntry& entry : kParsers)
		names.push_back(entry.name);
	return names;
}


std::vector<std::string>
ParseFlags(const std::string& name, const std::string& text)
{
	if (name == "benchmark" && text.find("Test canceled early") != std::string::npos)
		return {"CANCELED"};
	return {};
}

}	// namespace rb
