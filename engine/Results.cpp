/**
 * @file Results.cpp
 * @brief Rows, ledger, throttle flags, summaries.
 */
#include "Results.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace rb {

namespace {

std::string
JoinFlags(const std::vector<std::string>& flags)
{
	std::string text;
	for (const std::string& flag : flags)
		text += (text.empty() ? "" : " ") + flag;
	return text;
}


/** @brief Ledger fields must not contain tabs or newlines. */
std::string
Field(const std::string& text)
{
	if (text.empty())
		return "-";
	std::string clean = text;
	for (char& c : clean) {
		if (c == '\t' || c == '\n' || c == '\r')
			c = ' ';
	}
	return clean;
}


std::string
Unfield(const std::string& text)
{
	return text == "-" ? std::string() : text;
}

}	// namespace


std::string
JsonString(const std::string& text)
{
	std::string out = "\"";
	for (unsigned char c : text) {
		switch (c) {
			case '"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default:
				if (c < 0x20) {
					char buffer[8];
					snprintf(buffer, sizeof(buffer), "\\u%04x", c);
					out += buffer;
				} else
					out += static_cast<char>(c);
		}
	}
	return out + "\"";
}


std::string
JsonNumber(double value)
{
	if (!std::isfinite(value))
		return "null";
	char buffer[64];
	// Integral values (counts, microsecond times) as plain integers: the shortest %g
	// form below would print e.g. 334914976630 as 3.3491497663e+11.
	if (std::fabs(value) < 9007199254740992.0 && value == std::floor(value)) {
		snprintf(buffer, sizeof(buffer), "%.0f", value);
		return buffer;
	}
	// %.17g round-trips; shorter forms are tried first for readability.
	for (int precision = 6; precision <= 17; precision++) {
		snprintf(buffer, sizeof(buffer), "%.*g", precision, value);
		if (strtod(buffer, nullptr) == value)
			break;
	}
	return buffer;
}


void
Row::AddFlag(const std::string& flag)
{
	if (!HasFlag(flag))
		flags.push_back(flag);
}


bool
Row::HasFlag(const std::string& flag) const
{
	return std::find(flags.begin(), flags.end(), flag) != flags.end();
}


std::string
RowToJson(const RowContext& context, const Row& row)
{
	std::string flags = "[";
	for (size_t i = 0; i < row.flags.size(); i++)
		flags += (i > 0 ? "," : "") + JsonString(row.flags[i]);
	flags += "]";

	return std::string("{\"schema\":2")
		+ ",\"run\":" + JsonString(context.run)
		+ ",\"campaign\":" + (context.campaign.empty() ? "null" : JsonString(context.campaign))
		+ ",\"machine\":" + JsonString(context.machine)
		+ ",\"arch\":" + JsonString(context.arch)
		+ ",\"env\":" + JsonString(context.env)
		+ ",\"kit\":" + JsonString(context.kit)
		+ ",\"suite_kit\":" + JsonString(row.suiteKit)
		+ ",\"frontend\":" + JsonString(context.frontend)
		+ ",\"suite\":" + JsonString(row.suite)
		+ ",\"suite_version\":" + std::to_string(row.suiteVersion)
		+ ",\"tier\":" + JsonString(context.tier)
		+ ",\"bench\":" + JsonString(row.bench)
		+ ",\"metric\":" + JsonString(row.metric)
		+ ",\"value\":" + (row.hasValue ? JsonNumber(row.value) : "null")
		+ ",\"unit\":" + JsonString(row.unit)
		+ ",\"better\":" + JsonString(row.better)
		+ ",\"class\":" + JsonString(row.klass)
		+ ",\"side\":" + (context.side.empty() ? "null" : JsonString(context.side))
		+ ",\"block\":" + (context.block == 0 ? "null" : std::to_string(context.block))
		+ ",\"rep\":" + std::to_string(row.rep)
		+ ",\"attempt\":" + std::to_string(row.attempt)
		+ ",\"flags\":" + flags
		+ ",\"t_mono_us\":" + std::to_string(row.tMonoUs)
		+ "}";
}


ThrottleSummary
FlagThrottle(std::vector<Row>* rows, double maxDrift)
{
	ThrottleSummary summary;
	auto isSentinel = [](const Row& row) {
		return row.bench == "sentinel" && row.hasValue;
	};
	for (const Row& row : *rows) {
		if (isSentinel(row))
			summary.sentinelMbps.push_back(row.value);
	}
	if (summary.sentinelMbps.empty())
		return summary;

	double first = summary.sentinelMbps[0];
	std::vector<double> drift;
	for (double value : summary.sentinelMbps)
		drift.push_back(first > 0 ? std::fabs(value - first) / first : 0);
	summary.maxDrift = *std::max_element(drift.begin(), drift.end());
	summary.throttleSuspect = summary.maxDrift > maxDrift;

	// Segment k holds the rows after sentinel k (0-based); -1 before the first.
	int segment = -1;
	for (Row& row : *rows) {
		if (isSentinel(row)) {
			segment++;
			continue;
		}
		if (segment < 0)
			continue;
		double bound = drift[segment];
		if (segment + 1 < static_cast<int>(drift.size()))
			bound = std::max(bound, drift[segment + 1]);
		if (bound > maxDrift)
			row.AddFlag("THROTTLE_SUSPECT");
	}
	return summary;
}


std::string
FormatLedgerLine(const LedgerEntry& entry)
{
	std::ostringstream line;
	line << entry.seq << '\t' << Field(entry.kind) << '\t' << Field(entry.suite) << '\t'
		<< Field(entry.bench) << '\t' << entry.rep << '\t' << entry.attempt << '\t'
		<< (entry.final ? 1 : 0) << '\t' << Field(entry.raw) << '\t'
		<< entry.durationUs << '\t' << entry.exitCode << '\t' << entry.signal << '\t'
		<< Field(JoinFlags(entry.flags)) << '\t' << entry.startUs << '\t'
		<< Field(entry.note) << '\t' << entry.userUs << '\t' << entry.sysUs << '\n';
	return line.str();
}


bool
ParseLedgerLine(const std::string& line, LedgerEntry* entry)
{
	std::vector<std::string> fields;
	std::string text = line;
	if (!text.empty() && text.back() == '\n')
		text.pop_back();
	size_t start = 0;
	while (true) {
		size_t tab = text.find('\t', start);
		fields.push_back(text.substr(start, tab == std::string::npos ? tab : tab - start));
		if (tab == std::string::npos)
			break;
		start = tab + 1;
	}
	if (fields.size() != 14 && fields.size() != 16)
		return false;
	char* end;
	auto number = [&end](const std::string& field, long long* value) {
		*value = strtoll(field.c_str(), &end, 10);
		return !field.empty() && *end == '\0';
	};
	long long seq, rep, attempt, final, duration, exitCode, signal, startUs;
	if (!number(fields[0], &seq) || !number(fields[4], &rep)
		|| !number(fields[5], &attempt) || !number(fields[6], &final)
		|| !number(fields[8], &duration) || !number(fields[9], &exitCode)
		|| !number(fields[10], &signal) || !number(fields[12], &startUs))
		return false;
	*entry = LedgerEntry();
	entry->seq = static_cast<int>(seq);
	entry->kind = Unfield(fields[1]);
	entry->suite = Unfield(fields[2]);
	entry->bench = Unfield(fields[3]);
	entry->rep = static_cast<int>(rep);
	entry->attempt = static_cast<int>(attempt);
	entry->final = final != 0;
	entry->raw = Unfield(fields[7]);
	entry->durationUs = duration;
	entry->exitCode = static_cast<int>(exitCode);
	entry->signal = static_cast<int>(signal);
	std::istringstream flags(Unfield(fields[11]));
	std::string flag;
	while (flags >> flag)
		entry->flags.push_back(flag);
	entry->startUs = startUs;
	entry->note = Unfield(fields[13]);
	if (fields.size() == 16) {
		long long user, system;
		if (!number(fields[14], &user) || !number(fields[15], &system))
			return false;
		entry->userUs = user;
		entry->sysUs = system;
	}
	return true;
}


Summary
Summarize(std::vector<double> values)
{
	Summary summary;
	if (values.empty())
		return summary;
	std::sort(values.begin(), values.end());
	summary.n = static_cast<int>(values.size());
	size_t middle = values.size() / 2;
	summary.median = values.size() % 2 == 1
		? values[middle] : (values[middle - 1] + values[middle]) / 2;
	summary.min = values.front();
	summary.max = values.back();
	summary.spread = summary.median != 0
		? (summary.max - summary.min) / std::fabs(summary.median) : 0;
	return summary;
}

}	// namespace rb
