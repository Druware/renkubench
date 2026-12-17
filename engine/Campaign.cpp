/**
 * @file Campaign.cpp
 * @brief Campaign file and planning.
 */
#include "Campaign.h"

#include "FileUtil.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace rb {

namespace {

std::string
Join(const std::vector<std::string>& items, const char* separator)
{
	std::string text;
	for (size_t i = 0; i < items.size(); i++)
		text += (i > 0 ? separator : "") + items[i];
	return text;
}

}	// namespace


int
Campaign::RunsOn(const std::string& side) const
{
	int count = 0;
	for (const CampaignRun& run : runs)
		count += run.side == side ? 1 : 0;
	return count;
}


int
Campaign::NextIndex() const
{
	// The k-th run of a side fills the k-th slot of that side in the order.
	int doneA = RunsOn("A"), doneB = RunsOn("B");
	for (size_t i = 0; i < order.size(); i++) {
		if (order[i] == 'A' && doneA-- > 0)
			continue;
		if (order[i] == 'B' && doneB-- > 0)
			continue;
		return static_cast<int>(i);
	}
	return -1;
}


std::string
Campaign::NextSide() const
{
	int next = NextIndex();
	return next < 0 ? std::string() : std::string(1, order[next]);
}


std::string
CampaignPath(const std::string& runRoot, const std::string& name)
{
	return runRoot + "/campaigns/" + name + ".campaign";
}


std::string
NormalizeOrder(const std::string& order)
{
	std::string normalized;
	for (char c : order) {
		if (isspace(static_cast<unsigned char>(c)) || c == ',')
			continue;
		c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
		if (c != 'A' && c != 'B')
			return std::string();
		normalized += c;
	}
	return normalized;
}


std::string
FormatCampaign(const Campaign& campaign)
{
	std::ostringstream text;
	std::string order;
	for (char c : campaign.order)
		order += (order.empty() ? "" : " ") + std::string(1, c);
	text << "# renkubench campaign (SPEC §7.1). Written by renkubench; mode, tier and suites\n"
		<< "# are fixed for the campaign.\n"
		<< "name\t\t" << campaign.name << "\n"
		<< "mode\t\t" << campaign.mode << "\n"
		<< "tier\t\t" << campaign.tier << "\n"
		<< "suites\t\t" << Join(campaign.suites, " ") << "\n"
		<< "order\t\t" << order << "\n"
		<< "calibration\t" << (campaign.calibration ? "yes" : "no") << "\n";
	if (!campaign.expect.empty())
		text << "expect\t\t" << Join(campaign.expect, " ") << "\n";
	text << "created\t\t" << campaign.created << "\n";
	for (const CampaignRun& run : campaign.runs) {
		text << "run " << run.id << " { side " << run.side << "; block " << run.block
			<< "; identity " << (run.identity.empty() ? "ok" : run.identity) << " }\n";
	}
	return text.str();
}


bool
CampaignFromTree(const SettingsNode& root, Campaign* campaign, std::string* error)
{
	*campaign = Campaign();
	campaign->name = root.Value("name");
	campaign->mode = root.Value("mode", "image");
	campaign->tier = root.Value("tier");
	campaign->created = root.Value("created");
	if (const SettingsNode* suites = root.Find("suites"))
		campaign->suites = suites->values;
	std::sort(campaign->suites.begin(), campaign->suites.end());
	if (const SettingsNode* order = root.Find("order"))
		campaign->order = NormalizeOrder(Join(order->values, ""));
	if (const SettingsNode* expect = root.Find("expect"))
		campaign->expect = expect->values;
	campaign->calibration = root.Value("calibration", "no") == "yes";
	if (campaign->name.empty() || campaign->tier.empty() || campaign->suites.empty()
		|| campaign->order.empty() || (campaign->mode != "image" && campaign->mode != "overlay")) {
		*error = "campaign file lacks name, tier, suites or a valid order and mode";
		return false;
	}
	for (const SettingsNode& node : root.children) {
		if (node.name != "run")
			continue;
		CampaignRun run;
		run.id = node.values.empty() ? "" : node.values[0];
		run.side = node.Value("side");
		run.block = atoi(node.Value("block", "0").c_str());
		run.identity = node.Value("identity", "ok");
		if (run.id.empty() || (run.side != "A" && run.side != "B")) {
			*error = "campaign run entry without id or side";
			return false;
		}
		campaign->runs.push_back(run);
	}
	return true;
}


bool
LoadCampaign(const std::string& path, const SettingsParser& parser, Campaign* campaign,
	std::string* error)
{
	std::string text;
	if (!ReadFile(path, &text)) {
		*error = path + ": no such campaign";
		return false;
	}
	SettingsNode root;
	if (!parser || !parser(text, &root)) {
		*error = path + ": cannot be parsed";
		return false;
	}
	if (!CampaignFromTree(root, campaign, error)) {
		*error = path + ": " + *error;
		return false;
	}
	return true;
}


std::string
CampaignMismatch(const Campaign& campaign, const std::string& mode, const std::string& tier,
	std::vector<std::string> suites)
{
	std::sort(suites.begin(), suites.end());
	if (mode != campaign.mode)
		return "campaign " + campaign.name + " is in " + campaign.mode + " mode, this run is "
			+ mode;
	if (tier != campaign.tier)
		return "campaign " + campaign.name + " uses tier " + campaign.tier + ", not " + tier;
	if (suites != campaign.suites)
		return "campaign " + campaign.name + " uses suites " + Join(campaign.suites, ",")
			+ ", not " + Join(suites, ",");
	return std::string();
}


std::string
NextHint(const Campaign& campaign)
{
	int next = campaign.NextIndex();
	if (next < 0)
		return "complete: all " + std::to_string(campaign.order.size()) + " planned runs done";
	std::string side = std::string(1, campaign.order[next]);
	int total = static_cast<int>(std::count(campaign.order.begin(), campaign.order.end(),
		campaign.order[next]));
	int number = campaign.RunsOn(side) + 1;
	std::string hint = "next: side " + side + ", run " + std::to_string(number) + " of "
		+ std::to_string(total);
	if (campaign.mode == "overlay")
		return hint + " (overlay: all blocks run in one session with --overlay-dir)";
	if (campaign.calibration)
		return hint + " (calibration: same system on both sides)";
	return hint + " - boot the " + (side == "A" ? "base" : "candidate")
		+ " image, then start within 10 min of boot";
}

}	// namespace rb
