/**
 * @file Report.h
 * @brief Comparison output: fixed-width text and PR-ready Markdown (SPEC §9.3).
 */
#ifndef RENKUBENCH_REPORT_H
#define RENKUBENCH_REPORT_H

#include "Compare.h"
#include "RunData.h"

#include <string>

namespace rb {

/**
 * @brief The comparison as text or Markdown.
 *
 * Sections (SPEC §9.3): header (VM banner for VMs), what was compared,
 * summary (label counts, A/A false-positive rate, significant rows), one
 * table per suite (info rows under <details> in Markdown), not measured,
 * flags and limitations, how to reproduce.
 */
std::string FormatComparison(const Comparison& comparison, bool markdown);

/** @brief Per-suite summary of one run (n, median, min, max, spread), as compare.py did. */
std::string FormatRunSummary(const RunData& run, bool markdown);

/** @brief compare.py's number format: >= 1000 "%.0f", >= 10 "%.1f", else "%.3g". */
std::string FormatNumber(double value);

}	// namespace rb

#endif	// RENKUBENCH_REPORT_H
