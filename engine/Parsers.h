/**
 * @file Parsers.h
 * @brief Benchmark output parsers (ported from the Pi harness's parse.py).
 *
 * Stage 2 covers the kernel suite and the sentinel. Each parser turns the raw
 * output of one rep into measurements; an empty result means "no data".
 */
#ifndef RENKUBENCH_PARSERS_H
#define RENKUBENCH_PARSERS_H

#include <cstdint>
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

/**
 * @brief The "wall" parser: the engine's own measurement of a step (SPEC
 *        §5.4.4: the engine times compile steps itself). wall_s from the step
 *        duration (first spawn to last exit), user_s and sys_s from the
 *        children's rusage. Parse("wall", text) returns nothing; the run calls this.
 */
std::vector<Measurement> WallMeasurements(int64_t durationUs, int64_t userUs, int64_t sysUs);

/** @brief Names of all parsers, in registration order. */
std::vector<std::string> ParserNames();

/**
 * @brief Row flags a parser derives from the output (parse.py: Benchmark's
 *        "Test canceled early" -> CANCELED).
 */
std::vector<std::string> ParseFlags(const std::string& name, const std::string& text);

/** @brief True if a parser named @p name exists. */
bool HasParser(const std::string& name);

/**
 * @brief Runs parser @p name over @p text.
 * @return The measurements; empty if nothing parsed or the parser is unknown.
 *
 * Kernel: syscall_time ("X usecs/syscall"), syscallbench ("<what> time: N
 * nanoseconds"), ctxbench ("<min|mean|max> latency: X"), fork ("Time: N
 * microseconds."), exec ("time: N microseconds"). Sentinels: sentinel
 * (rb_sentinel's "sentinel mbps=X ..." line), openssl (`openssl speed`).
 * cpu: libroot ("name key=value ..."), memspeed ("size = N bytes: X MB/s"
 * under WRITE/READ headers; 32 KiB, 1 MiB and the largest size), 7z ("Avr:"
 * and "Tot:" lines). draw: alpha ("<mode> <label> X us/op", minimum per row
 * over concatenated runs), benchmark (lines/glyphs per second, average
 * iteration time), ipcbench ("<label>: X us"), exact ("PASS|FAIL: N of M
 * cases differ"). compile: time (bash `time`, default or TIMEFORMAT form).
 * browser: speedometer, jetstream, scroll, pageload (Browser.h).
 * As in parse.py, a malformed number where parse.py's float() would raise
 * makes the whole parse empty.
 */
std::vector<Measurement> Parse(const std::string& name, const std::string& text);

}	// namespace rb

#endif	// RENKUBENCH_PARSERS_H
