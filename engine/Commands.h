/**
 * @file Commands.h
 * @brief The `compare`, `report` and `calibrate` commands (SPEC §8, §9.3), portable.
 *
 * Usage (exit status 0 ok, 1 error, 2 usage):
 *
 *   compare [--md] [--timekeeping] [--calib-dir D] [--legacy-machine N] [--legacy-env E]
 *           <run>... [--vs <run>...]
 *       One run: per-suite summary. Two runs: first = base (A), second = candidate (B).
 *       --vs: the runs before it are side A, the runs after it side B (each run one
 *       block). More than two runs without --vs: grouped by their campaign side.
 *       <run> is a run directory or a run id under <run_root>/runs. Shell-harness run
 *       directories (schema 1) are read too; their machine name and environment are
 *       declared with --legacy-machine and --legacy-env.
 *   report <campaign> [--md] [--timekeeping] [--calib-dir D]
 *       Compares side A with side B of the campaign's runs in <run_root>/runs and writes
 *       <run_root>/campaigns/<campaign>/report.md and compare.txt.
 *   calibrate [--calib-dir D] [--legacy-machine N] [--legacy-env E] <x1> <y1> [<x2> <y2>...]
 *       A/A calibration (SPEC §8.3 V8): each pair (x, y) is two runs of the same system.
 *       Writes <calib dir>/<fingerprint>/<suite> for every suite the runs contain.
 *
 * The calibration directory defaults to <run_root>/calib.
 */
#ifndef RENKUBENCH_COMMANDS_H
#define RENKUBENCH_COMMANDS_H

#include "Manifest.h"

#include <cstdio>
#include <string>
#include <vector>

namespace rb {

/** @brief What the commands need from the front end. */
struct CommandContext {
	std::string runRoot;
	std::vector<SuiteSpec> suites;
	FILE* out = stdout;
	FILE* err = stderr;
};

int CompareCommand(const std::vector<std::string>& args, const CommandContext& context);
int ReportCommand(const std::vector<std::string>& args, const CommandContext& context);
int CalibrateCommand(const std::vector<std::string>& args, const CommandContext& context);

}	// namespace rb

#endif	// RENKUBENCH_COMMANDS_H
