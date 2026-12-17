/**
 * @file Campaign.h
 * @brief Campaigns (SPEC §7.1): a name, its fixed mode/tier/suites, the planned
 *        side order and the runs made so far.
 *
 * Stored as `<run_root>/campaigns/<name>.campaign` in driver_settings format:
 *
 *     name         strcmp
 *     mode         image             # image or overlay
 *     tier         quick
 *     suites       cpu kernel        # sorted
 *     order        A B B A A B
 *     calibration  no                # yes: both sides run the same system (A/A, V8)
 *     expect       kernel_arm64      # files the patch may change (optional, §7.4)
 *     created      2026-12-16T22:06:23Z
 *     run 20261216T220623Z-0001-pi4-aa-A { side A; block 1; identity ok }
 *
 * Parsing goes through a driver_settings parser passed in by the caller
 * (libroot on Haiku), so this module is portable.
 */
#ifndef RENKUBENCH_CAMPAIGN_H
#define RENKUBENCH_CAMPAIGN_H

#include "Settings.h"

#include <functional>
#include <string>
#include <vector>

namespace rb {

/** @brief A driver_settings text parser (ParseDriverSettingsTree on Haiku). */
typedef std::function<bool(const std::string&, SettingsNode*)> SettingsParser;

/** @brief One run of a campaign. */
struct CampaignRun {
	std::string id;
	std::string side;		///< "A" or "B"
	int block = 0;
	std::string identity;	///< "ok", "NO_CHANGE" or "CONFOUNDED" (SPEC §7.1)
};

/** @brief A campaign. */
struct Campaign {
	std::string name;
	std::string mode = "image";
	std::string tier;
	std::vector<std::string> suites;	///< sorted
	std::string order = "ABBAAB";
	bool calibration = false;
	std::vector<std::string> expect;	///< file names the patch may change; empty = not given
	std::string created;
	std::vector<CampaignRun> runs;

	/** @brief Runs made on @p side. */
	int RunsOn(const std::string& side) const;
	/** @brief Position in the order of the next run (0-based), or -1 when complete. */
	int NextIndex() const;
	/** @brief "A"/"B" of the next planned run, or "" when complete. */
	std::string NextSide() const;
};

/** @brief `<run_root>/campaigns/<name>.campaign`. */
std::string CampaignPath(const std::string& runRoot, const std::string& name);

/** @brief The campaign file text. */
std::string FormatCampaign(const Campaign& campaign);

/** @brief Builds a campaign from a parsed file; false with @p error on bad content. */
bool CampaignFromTree(const SettingsNode& root, Campaign* campaign, std::string* error);

/** @brief Reads a campaign file; false with @p error if missing or bad. */
bool LoadCampaign(const std::string& path, const SettingsParser& parser, Campaign* campaign,
	std::string* error);

/**
 * @brief Why a run may not join @p campaign ("" = it may): mode, tier and the
 *        suite list are fixed when the campaign is created (SPEC §7.1).
 */
std::string CampaignMismatch(const Campaign& campaign, const std::string& mode,
	const std::string& tier, std::vector<std::string> suites);

/** @brief The "what run is next" line of SPEC §7.1. */
std::string NextHint(const Campaign& campaign);

/** @brief Normalizes an order string ("A B B A", "abba") to "ABBA"; "" if invalid. */
std::string NormalizeOrder(const std::string& order);

}	// namespace rb

#endif	// RENKUBENCH_CAMPAIGN_H
