/**
 * @file Parsers.cpp
 * @brief Parsers for the kernel suite and the sentinel.
 *
 * Same matching rules as parse.py (build-arm64/rpi4/bench/tools/parse.py):
 * line-anchored where parse.py used re.M with "^", anywhere otherwise.
 */
#include "Parsers.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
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
		if (name == entry.name)
			return entry.function(text);
	}
	return {};
}

}	// namespace rb
