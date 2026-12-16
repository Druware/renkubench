/**
 * @file KitInfo.h
 * @brief kit_id and suite_kit_id from kit.sha256 (SPEC §2.6, §4.1).
 *
 * Same definition as kits/build/kit-ids.sh, so the ids a run records equal
 * the ids written at build time (kit-ids.txt).
 */
#ifndef RENKUBENCH_KIT_INFO_H
#define RENKUBENCH_KIT_INFO_H

#include <string>
#include <vector>

namespace rb {

/** @brief First 12 hex digits of the sha256 of the kit.sha256 text. */
std::string KitId(const std::string& kitSha256);

/**
 * @brief First 12 hex digits of the sha256 over the kit.sha256 lines of
 *        @p items, in file order, each ending in "\n".
 * @param missing Receives the items that have no line (then the result is "").
 */
std::string SuiteKitId(const std::string& kitSha256,
	const std::vector<std::string>& items, std::vector<std::string>* missing);

/** @brief The sha256 recorded for @p item, or "". */
std::string KitItemHash(const std::string& kitSha256, const std::string& item);

}	// namespace rb

#endif	// RENKUBENCH_KIT_INFO_H
