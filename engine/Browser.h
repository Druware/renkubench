/**
 * @file Browser.h
 * @brief Browser suite support (SPEC §5.4.6): raw-file sections, scoring and the
 *        browser fingerprint.
 *
 * A browser step's raw file holds wklrun's own output followed by sections the
 * runner appends after the timed window, each starting with a line
 * "==== <name>":
 *
 *   ==== rb_httpd     rb_httpd's stdout and stderr
 *   ==== log          rb_httpd's log: the shim's /__log lines, DONE, REPORT, MISSING
 *   ==== report       the body of JetStream's POST /report
 *   ==== memory       "samples=<n> last_bytes=<b> peak_bytes=<b>" from the monitor
 *
 * so `reparse` sees everything the parsers use. Scoring is the perf780
 * harness's: Speedometer as score.py (RESULTJSON[n] chunks, a JSON string
 * holding the results JSON; Score.mean and Iteration-<n>-Total means),
 * JetStream as jsscore.py (geometric mean of every test's Score.current[0]).
 * A "MISSING <path>" log line (a page kit file was not found) makes every
 * browser parser return nothing, so the step is NO_DATA.
 */
#ifndef RENKUBENCH_BROWSER_H
#define RENKUBENCH_BROWSER_H

#include "Parsers.h"

#include <map>
#include <string>
#include <vector>

namespace rb {

/** @brief "==== <name>\n", the line that starts section @p name. */
std::string BrowserSectionHeader(const std::string& name);

/** @brief Splits a browser raw file into its sections; "" is the text before the first. */
std::map<std::string, std::string> BrowserSections(const std::string& text);

/** @brief Speedometer: score (runs/min), score_delta, iter_<n>_total_ms, memory. */
std::vector<Measurement> ParseSpeedometer(const std::string& text);

/** @brief JetStream: score (geomean), <test>_score per test, memory. */
std::vector<Measurement> ParseJetStream(const std::string& text);

/** @brief scroll.html: frames, worst_frame_ms, duration_ms, memory. */
std::vector<Measurement> ParseScroll(const std::string& text);

/**
 * @brief pageload.html: per page, <page>_ms = median of the loads after the
 *        first, <page>_first_ms = the first load; memory.
 */
std::vector<Measurement> ParsePageload(const std::string& text);

/** @brief JIT state of WebKitLegacy's JavaScriptCore by arch (SPEC §5.4.6): "jit" or "cloop". */
std::string BrowserJit(const std::string& arch);

/**
 * @brief The browser fingerprint (SPEC §5.4.6, §8.6): engine, JIT state, the JSC
 *        options passed as environment (sorted) and where the pages come from.
 *        Two runs' browser rows are comparable only if this text is equal.
 */
std::string BrowserFingerprint(const std::string& arch, std::vector<std::string> jscEnv);

/** @brief Words of @p text that look like JSC options ("JSC_<name>=<value>"); others go to @p bad. */
std::vector<std::string> JscEnvironment(const std::string& text, std::vector<std::string>* bad);

}	// namespace rb

#endif	// RENKUBENCH_BROWSER_H
