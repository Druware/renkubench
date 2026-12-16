/**
 * @file Process.h
 * @brief Runs a helper program as a child process and captures its output.
 */
#ifndef RENKUBENCH_PROCESS_H
#define RENKUBENCH_PROCESS_H

#include <string>
#include <vector>

namespace rb {

/**
 * @brief Runs @p argv (argv[0] searched in PATH) with stdin from /dev/null.
 * @param argv Program and arguments; must not be empty.
 * @param output Receives everything the child wrote to stdout.
 * @return The child's exit status (0-255), or -1 if it could not be
 *         started, was killed by a signal or could not be waited for.
 *
 * stderr is discarded. Not for timed steps: this is the detection helper,
 * used outside timed windows only.
 */
int RunAndCapture(const std::vector<std::string>& argv, std::string* output);

/** @brief Searches PATH for an executable @p name; returns its path or "". */
std::string FindInPath(const std::string& name);

}	// namespace rb

#endif	// RENKUBENCH_PROCESS_H
