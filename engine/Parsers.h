/**
 * @file Parsers.h
 * @brief Benchmark output parsers (ported from the Pi harness's parse.py).
 *
 * Stage 2 covers the kernel suite and the sentinel. Each parser turns the raw
 * output of one rep into measurements; an empty result means "no data".
 */
#ifndef RENKUBENCH_PARSERS_H
#define RENKUBENCH_PARSERS_H

#include <string>
#include <vector>

namespace rb {

/** @brief One parsed value. */
struct Measurement {
	std::string metric;
	double value = 0;
	std::string unit;
	std::string better;		///< "higher" or "lower"
};

/** @brief True if a parser named @p name exists. */
bool HasParser(const std::string& name);

/**
 * @brief Runs parser @p name over @p text.
 * @return The measurements; empty if nothing parsed or the parser is unknown.
 *
 * Parsers: syscall_time ("X usecs/syscall"), syscallbench ("<what> time: N
 * nanoseconds"), ctxbench ("<min|mean|max> latency: X"), fork ("Time: N
 * microseconds."), exec ("time: N microseconds"), sentinel (rb_sentinel's
 * "sentinel mbps=X ..." line).
 */
std::vector<Measurement> Parse(const std::string& name, const std::string& text);

}	// namespace rb

#endif	// RENKUBENCH_PARSERS_H
