/**
 * @file Detect.h
 * @brief Machine facts detected on the machine under test (SPEC §3.2, §3.3). Haiku only.
 */
#ifndef RENKUBENCH_DETECT_H
#define RENKUBENCH_DETECT_H

#include "KeyValue.h"
#include "Settings.h"

namespace rb {

/**
 * @brief Collects all detected facts and the settings into @p out.
 *
 * Runs `listdev -d` and, when a desktop is up, `screenmode -s` as child
 * processes; everything else uses kernel and libroot calls. Must only be
 * called outside timed windows. Key groups, in order: `detect.*`, `arch`,
 * `cpu.*`, `ram.*`, `os.*`, `kernel.*`, `uptime_us`, `desktop`, `screen.*`,
 * `cap.*`, `identity.<path>`, `packages.*`, `libdir.<path>`, `devices.*`,
 * `vm.*`, `env*`, `settings.*`.
 */
void DetectMachine(const Settings& settings, KeyValueList* out);

}	// namespace rb

#endif	// RENKUBENCH_DETECT_H
