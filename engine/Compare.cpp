/**
 * @file Compare.cpp
 * @brief Verdict engine (SPEC §8) and A/A calibration (V8).
 */
#include "Compare.h"

#include "FileUtil.h"
#include "Sha256.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>
#include <sstream>

namespace rb {

namespace {

const double kFloor = 0.01;			///< SPEC §8.1/V4 minimum floor
const double kVmFloor = 0.05;		///< SPEC §8.5 vm-hw floor
const double kDemoteSpread = 0.10;	///< SPEC V8: A/A within-run spread median
const double kCalibFactor = 1.5;	///< SPEC V8: calib_floor = 1.5 x largest A/A |gain|

bool
Valid(const ResultRow& row)
{
	return row.hasValue && !row.HasFlag("CONTAMINATED") && !row.HasFlag("NO_DATA")
		&& !row.HasFlag("TIMEOUT");
}


/** @brief Gain of @p candidate over @p base, positive = better; false if base median is 0. */
bool
SignedGain(const Summary& base, const Summary& candidate, const std::string& better,
	double* gain)
{
	if (base.n == 0 || candidate.n == 0 || base.median == 0)
		return false;
	*gain = (candidate.median - base.median) / std::fabs(base.median);
	if (better == "lower")
		*gain = -*gain;
	return true;
}


/** @brief Valid values of (suite, bench, metric) in one run. */
std::vector<double>
Values(const RunData& run, const std::string& suite, const std::string& bench,
	const std::string& metric)
{
	std::vector<double> values;
	for (const ResultRow& row : run.rows) {
		if (row.suite == suite && row.bench == bench && row.metric == metric && Valid(row))
			values.push_back(row.value);
	}
	return values;
}


bool
SuiteThrottled(const std::vector<const RunData*>& runs, const std::string& suite)
{
	for (const RunData* run : runs) {
		for (const ResultRow& row : run->rows) {
			if (row.suite == suite && row.HasFlag("THROTTLE_SUSPECT"))
				return true;
		}
	}
	return false;
}


/** @brief (bench, metric) keys of a suite in first-appearance order. */
std::vector<std::pair<std::string, std::string>>
MetricKeys(const std::vector<const RunData*>& runs, const std::string& suite)
{
	std::vector<std::pair<std::string, std::string>> keys;
	for (const RunData* run : runs) {
		for (const ResultRow& row : run->rows) {
			if (row.suite != suite || row.metric == "skipped" || row.metric == "no_data")
				continue;
			auto key = std::make_pair(row.bench, row.metric);
			if (std::find(keys.begin(), keys.end(), key) == keys.end())
				keys.push_back(key);
		}
	}
	return keys;
}


const ResultRow*
FirstRow(const std::vector<const RunData*>& runs, const std::string& suite,
	const std::string& bench, const std::string& metric)
{
	for (const RunData* run : runs) {
		for (const ResultRow& row : run->rows) {
			if (row.suite == suite && row.bench == bench && row.metric == metric)
				return &row;
		}
	}
	return nullptr;
}


bool
IsVerdictLabel(const std::string& label)
{
	return label == "IMPROVEMENT" || label == "REGRESSION" || label == "?"
		|| label == "VM:IMPROVEMENT" || label == "VM:REGRESSION" || label == "VM:?";
}

}	// namespace


std::vector<std::pair<std::string, std::string>>
FingerprintFields(const RunData& run)
{
	return {
		{"machine", run.machine},
		{"arch", run.arch},
		{"cpu.model", run.cpuModel},
		{"cpu.count", run.cpuCount},
		{"ram.mib", run.ramMib},
		{"env", run.env},
		{"hypervisor", run.hypervisor},
		{"acceleration", run.acceleration},
	};
}


std::string
FingerprintId(const RunData& run)
{
	std::string text;
	for (const auto& field : FingerprintFields(run))
		text += field.first + "=" + field.second + "\n";
	text += "frontend=" + run.frontend + "\n";
	return Sha256Hex(text).substr(0, 12);
}


std::string
UptimeBand(int64_t uptimeUs)
{
	if (uptimeUs < 0)
		return "unknown";
	if (uptimeUs < 600000000LL)
		return "<10min";
	if (uptimeUs <= 3600000000LL)
		return "10-60min";
	return ">60min";
}


std::string
OldRuleVerdict(const Summary& base, const Summary& candidate, const std::string& better,
	bool throttled, double* gain)
{
	if (!SignedGain(base, candidate, better, gain))
		return "~";
	if (throttled)
		return "THROTTLE";
	double floor = std::max(2 * std::max(base.spread, candidate.spread), kFloor);
	if (std::fabs(*gain) <= floor)
		return "~";
	bool overlap = base.min <= candidate.max && candidate.min <= base.max;
	if (overlap)
		return "?";
	return *gain > 0 ? "IMPROVEMENT" : "REGRESSION";
}


// ---- calibration ----

const CalibrationMetric*
Calibration::Find(const std::string& bench, const std::string& metric) const
{
	for (const CalibrationMetric& entry : metrics) {
		if (entry.bench == bench && entry.metric == metric)
			return &entry;
	}
	return nullptr;
}


bool
Calibrate(const std::vector<std::pair<const RunData*, const RunData*>>& pairs,
	const std::string& suite, Calibration* calibration, std::string* error)
{
	*calibration = Calibration();
	if (pairs.empty()) {
		*error = "no A/A pairs";
		return false;
	}
	std::vector<const RunData*> runs;
	for (const auto& pair : pairs) {
		runs.push_back(pair.first);
		runs.push_back(pair.second);
	}
	const RunData& first = *runs[0];
	std::string fingerprint = FingerprintId(first);
	for (size_t i = 0; i < pairs.size(); i++) {
		if (pairs[i].first->identity != pairs[i].second->identity) {
			*error = "pair " + std::to_string(i + 1) + " (" + pairs[i].first->id + ", "
				+ pairs[i].second->id + "): identity files differ, not an A/A pair (CONFOUNDED)";
			return false;
		}
	}
	for (const RunData* run : runs) {
		if (FingerprintId(*run) != fingerprint) {
			*error = run->id + ": fingerprint differs from " + first.id;
			return false;
		}
		if (run->tier != first.tier) {
			*error = run->id + ": tier differs";
			return false;
		}
		auto kit = run->suiteKit.find(suite);
		auto firstKit = first.suiteKit.find(suite);
		if (kit == run->suiteKit.end() || firstKit == first.suiteKit.end()
			|| kit->second != firstKit->second) {
			*error = run->id + ": suite_kit of " + suite + " differs or is missing";
			return false;
		}
		auto version = run->suiteVersion.find(suite);
		if (version == run->suiteVersion.end()
			|| version->second != first.suiteVersion.at(suite)) {
			*error = run->id + ": suite_version of " + suite + " differs";
			return false;
		}
	}
	std::vector<std::pair<std::string, std::string>> keys = MetricKeys(runs, suite);
	if (keys.empty()) {
		*error = "no rows of suite " + suite;
		return false;
	}

	calibration->fingerprint = fingerprint;
	calibration->suite = suite;
	calibration->suiteVersion = first.suiteVersion.at(suite);
	calibration->suiteKit = first.suiteKit.at(suite);
	calibration->tier = first.tier;
	calibration->pairs = static_cast<int>(pairs.size());
	calibration->clockChecked = true;
	for (size_t i = 0; i < pairs.size(); i++) {
		calibration->runs += (i > 0 ? ";" : "") + pairs[i].first->id + "," + pairs[i].second->id;
		calibration->clockChecked = calibration->clockChecked && pairs[i].first->clockChecked
			&& pairs[i].second->clockChecked;
	}

	for (const auto& key : keys) {
		const ResultRow* meta = FirstRow(runs, suite, key.first, key.second);
		CalibrationMetric entry;
		entry.bench = key.first;
		entry.metric = key.second;
		std::vector<double> spreads;
		for (const auto& pair : pairs) {
			Summary x = Summarize(Values(*pair.first, suite, key.first, key.second));
			Summary y = Summarize(Values(*pair.second, suite, key.first, key.second));
			double gain;
			if (SignedGain(x, y, meta->better, &gain)) {
				entry.pairs++;
				entry.maxGain = std::max(entry.maxGain, std::fabs(gain));
				bool throttled = SuiteThrottled({pair.first, pair.second}, suite);
				std::string old = OldRuleVerdict(x, y, meta->better, throttled, &gain);
				entry.aaFlagged = entry.aaFlagged || old == "IMPROVEMENT" || old == "REGRESSION";
			}
			for (const Summary* summary : {&x, &y}) {
				if (summary->n >= 2)
					spreads.push_back(summary->spread);
			}
		}
		entry.floor = kCalibFactor * entry.maxGain;
		entry.medianSpread = spreads.empty() ? 0 : Summarize(spreads).median;
		entry.demoted = entry.medianSpread > kDemoteSpread;
		if (meta->klass == "verdict" && !meta->HasFlagPrefix("UNTRUSTED:")) {
			calibration->eligible++;
			calibration->aaFlagged += entry.aaFlagged ? 1 : 0;
		}
		calibration->metrics.push_back(entry);
	}
	return true;
}


std::string
FormatCalibration(const Calibration& calibration)
{
	std::ostringstream text;
	text << "# renkubench A/A calibration (SPEC §8.3 V8). One metric per line:\n"
		<< "# metric<TAB>bench<TAB>name<TAB>pairs<TAB>max_aa_gain<TAB>calib_floor"
			"<TAB>median_spread<TAB>class<TAB>aa_flagged\n"
		<< "fingerprint\t" << calibration.fingerprint << "\n"
		<< "suite\t" << calibration.suite << "\n"
		<< "suite_version\t" << calibration.suiteVersion << "\n"
		<< "suite_kit\t" << calibration.suiteKit << "\n"
		<< "tier\t" << calibration.tier << "\n"
		<< "clock_checked\t" << (calibration.clockChecked ? "yes" : "no") << "\n"
		<< "pairs\t" << calibration.pairs << "\n"
		<< "runs\t" << calibration.runs << "\n"
		<< "eligible\t" << calibration.eligible << "\n"
		<< "aa_flagged\t" << calibration.aaFlagged << "\n";
	for (const CalibrationMetric& entry : calibration.metrics) {
		text << "metric\t" << entry.bench << "\t" << entry.metric << "\t" << entry.pairs
			<< "\t" << JsonNumber(entry.maxGain) << "\t" << JsonNumber(entry.floor) << "\t"
			<< JsonNumber(entry.medianSpread) << "\t" << (entry.demoted ? "info" : "verdict")
			<< "\t" << (entry.aaFlagged ? "yes" : "no") << "\n";
	}
	return text.str();
}


bool
ParseCalibration(const std::string& text, Calibration* calibration)
{
	*calibration = Calibration();
	std::istringstream lines(text);
	std::string line;
	bool haveSuite = false;
	while (std::getline(lines, line)) {
		if (line.empty() || line[0] == '#')
			continue;
		std::vector<std::string> fields;
		size_t start = 0;
		while (true) {
			size_t tab = line.find('\t', start);
			fields.push_back(line.substr(start, tab == std::string::npos ? tab : tab - start));
			if (tab == std::string::npos)
				break;
			start = tab + 1;
		}
		const std::string& key = fields[0];
		if (key == "metric") {
			if (fields.size() != 9)
				return false;
			CalibrationMetric entry;
			entry.bench = fields[1];
			entry.metric = fields[2];
			entry.pairs = atoi(fields[3].c_str());
			entry.maxGain = strtod(fields[4].c_str(), nullptr);
			entry.floor = strtod(fields[5].c_str(), nullptr);
			entry.medianSpread = strtod(fields[6].c_str(), nullptr);
			entry.demoted = fields[7] == "info";
			entry.aaFlagged = fields[8] == "yes";
			calibration->metrics.push_back(entry);
			continue;
		}
		if (fields.size() != 2)
			return false;
		const std::string& value = fields[1];
		if (key == "fingerprint")
			calibration->fingerprint = value;
		else if (key == "suite") {
			calibration->suite = value;
			haveSuite = true;
		} else if (key == "suite_version")
			calibration->suiteVersion = atoi(value.c_str());
		else if (key == "suite_kit")
			calibration->suiteKit = value;
		else if (key == "tier")
			calibration->tier = value;
		else if (key == "clock_checked")
			calibration->clockChecked = value == "yes";
		else if (key == "pairs")
			calibration->pairs = atoi(value.c_str());
		else if (key == "runs")
			calibration->runs = value;
		else if (key == "eligible")
			calibration->eligible = atoi(value.c_str());
		else if (key == "aa_flagged")
			calibration->aaFlagged = atoi(value.c_str());
	}
	return haveSuite;
}


// ---- comparison ----

Comparison
Compare(const std::vector<const RunData*>& sideA, const std::vector<const RunData*>& sideB,
	const CompareOptions& options)
{
	Comparison comparison;
	// SPEC §8.4: an OVERLAY_NOT_APPLIED block is discarded.
	auto keep = [&comparison](const std::vector<const RunData*>& side) {
		std::vector<const RunData*> kept;
		for (const RunData* run : side) {
			if (std::find(run->runFlags.begin(), run->runFlags.end(), "OVERLAY_NOT_APPLIED")
					!= run->runFlags.end())
				comparison.discarded.push_back(run->id);
			else
				kept.push_back(run);
		}
		return kept;
	};
	std::vector<const RunData*> a = keep(sideA);
	std::vector<const RunData*> b = keep(sideB);
	comparison.a = a;
	comparison.b = b;
	std::vector<const RunData*> all = a;
	all.insert(all.end(), b.begin(), b.end());
	if (a.empty() || b.empty()) {
		comparison.incomparable = "OVERLAY_NOT_APPLIED: no valid block on side "
			+ std::string(a.empty() ? "A" : "B");
		return comparison;
	}
	const RunData& first = *all[0];
	comparison.env = first.env;

	// SPEC §8.6: run-level fingerprint and tier (§8.4: tier differs -> refused).
	std::vector<std::pair<std::string, std::string>> reference = FingerprintFields(first);
	reference.emplace_back("tier", first.tier);
	reference.emplace_back("mode", first.mode);
	for (const RunData* run : all) {
		std::vector<std::pair<std::string, std::string>> fields = FingerprintFields(*run);
		fields.emplace_back("tier", run->tier);
		fields.emplace_back("mode", run->mode);
		for (size_t i = 0; i < fields.size() && comparison.incomparable.empty(); i++) {
			if (fields[i].second != reference[i].second)
				comparison.incomparable = "INCOMPARABLE: " + fields[i].first;
		}
	}

	// SPEC §7.4: identity.
	for (const std::vector<const RunData*>* side : {&a, &b}) {
		for (const RunData* run : *side) {
			if (run->identity.empty())
				comparison.identity = "CONFOUNDED: " + run->id + " has no identity record";
			else if (run->identity != (*side)[0]->identity && comparison.identity.empty())
				comparison.identity = "CONFOUNDED: identity differs within side "
					+ std::string(side == &a ? "A" : "B") + " (" + run->id + ")";
		}
	}
	if (comparison.identity.empty()) {
		std::set<std::string> paths;
		for (const auto& entry : a[0]->identity)
			paths.insert(entry.first);
		for (const auto& entry : b[0]->identity)
			paths.insert(entry.first);
		for (const std::string& path : paths) {
			auto x = a[0]->identity.find(path);
			auto y = b[0]->identity.find(path);
			if (x == a[0]->identity.end() || y == b[0]->identity.end() || x->second != y->second)
				comparison.changedFiles.push_back(path);
		}
		if (comparison.changedFiles.empty())
			comparison.identity = "NO_CHANGE";
		for (const std::string& path : comparison.changedFiles) {
			std::string name = path.substr(path.rfind('/') + 1);
			if (!options.expectChanged.empty() && comparison.identity.empty()
				&& std::find(options.expectChanged.begin(), options.expectChanged.end(), name)
					== options.expectChanged.end())
				comparison.identity = "CONFOUNDED: " + name
					+ " changed, but the campaign expects changes only in the listed files";
		}
	}

	// Suites in canonical order, then any others; the sentinel is never compared.
	std::vector<std::string> names;
	std::set<std::string> seen;
	for (const RunData* run : all) {
		for (const ResultRow& row : run->rows)
			seen.insert(row.suite);
	}
	seen.erase("sentinel");
	for (const char* name : {"kernel", "cpu", "draw", "compile", "boot", "browser"}) {
		if (seen.erase(name) != 0)
			names.push_back(name);
	}
	names.insert(names.end(), seen.begin(), seen.end());

	bool envVmHw = first.env == "vm-hw";
	bool envVmEmulated = first.env == "vm-emulated" || (first.env.compare(0, 2, "vm") == 0
		&& !envVmHw);
	bool anyClockChecked = options.checkedMachines.count(first.machine) != 0;
	for (const RunData* run : all)
		anyClockChecked = anyClockChecked || run->clockChecked;

	for (const std::string& name : names) {
		SuiteResult suite;
		suite.name = name;
		const SuiteSpec* spec = nullptr;
		if (options.suites != nullptr) {
			for (const SuiteSpec& candidate : *options.suites) {
				if (candidate.name == name)
					spec = &candidate;
			}
		}

		// Suite-level comparability (SPEC §8.6).
		auto kitOf = [&name](const RunData* run) {
			auto found = run->suiteKit.find(name);
			return found == run->suiteKit.end() ? std::string("unknown") : found->second;
		};
		auto versionOf = [&name](const RunData* run) {
			auto found = run->suiteVersion.find(name);
			return found == run->suiteVersion.end() ? -1 : found->second;
		};
		bool drawLike = name == "draw" || name == "browser";
		bool uptimeConstraint = false;
		for (const RunData* run : all) {
			if (std::find(run->quirks.begin(), run->quirks.end(), "draw-bimodal-by-uptime")
					!= run->quirks.end())
				uptimeConstraint = name == "draw";
		}
		for (const RunData* run : all) {
			if (!suite.refusal.empty())
				break;
			if (kitOf(run) != kitOf(all[0]) || kitOf(run) == "incomplete")
				suite.refusal = "INCOMPARABLE: suite_kit";
			else if (versionOf(run) != versionOf(all[0]))
				suite.refusal = "INCOMPARABLE: suite_version";
			else if (drawLike && run->frontend != all[0]->frontend)
				suite.refusal = "INCOMPARABLE: frontend";
			else if (name == "browser" && run->browser != all[0]->browser)
				suite.refusal = "INCOMPARABLE: browser (engine, JIT or JSC options differ)";
			else if (uptimeConstraint && UptimeBand(run->uptimeUs) != UptimeBand(all[0]->uptimeUs))
				suite.refusal = "INCOMPARABLE: uptime_band";
		}

		// Calibration (V8).
		Calibration calibration;
		bool haveCalibration = false;
		std::string calibrationText;
		if (options.calibDir.empty()) {
			suite.calibration = "none (no calibration directory)";
		} else if (!ReadFile(options.calibDir + "/" + FingerprintId(first) + "/" + name,
				&calibrationText) || !ParseCalibration(calibrationText, &calibration)) {
			suite.calibration = "none for fingerprint " + FingerprintId(first);
		} else if (calibration.suiteKit != kitOf(all[0])
			|| calibration.suiteVersion != versionOf(all[0]) || calibration.tier != first.tier) {
			suite.calibration = "none: the calibration is for another suite_kit, version or tier";
		} else if (calibration.pairs < 2) {
			suite.calibration = "none: " + std::to_string(calibration.pairs)
				+ " A/A pair(s), V8 needs 2";
		} else {
			haveCalibration = true;
			suite.calibrated = true;
			suite.aaEligible = calibration.eligible;
			suite.aaFlagged = calibration.aaFlagged;
			suite.calibration = "ok (" + std::to_string(calibration.pairs) + " A/A pairs)";
			anyClockChecked = anyClockChecked || calibration.clockChecked;
		}

		// V7 conditions of the suite, in label order.
		std::vector<std::string> suiteReasons;
		bool throttled = false, gateFailed = false, envFlag = false, clockSkew = false,
			clockUnchecked = false;
		for (const RunData* run : all) {
			for (const std::string& flag : run->runFlags) {
				envFlag = envFlag || flag == "ENV_CONFLICT" || flag == "ENV_UNDECLARED";
				clockSkew = clockSkew || flag == "CLOCK_SKEW";
				clockUnchecked = clockUnchecked || flag == "CLOCK_UNCHECKED";
			}
			for (const ResultRow& row : run->rows) {
				if (row.suite != name)
					continue;
				throttled = throttled || row.HasFlag("THROTTLE_SUSPECT");
				envFlag = envFlag || row.HasFlag("ENV_CONFLICT") || row.HasFlag("ENV_UNDECLARED");
				clockSkew = clockSkew || row.HasFlag("CLOCK_SKEW");
				clockUnchecked = clockUnchecked || row.HasFlag("CLOCK_UNCHECKED");
				suite.flaggedThrottle += row.HasFlag("THROTTLE_SUSPECT") ? 1 : 0;
				suite.flaggedCrash += row.HasFlag("CRASH") ? 1 : 0;
				if (row.metric == "skipped") {
					std::string skip;
					for (const std::string& flag : row.flags) {
						if (flag.compare(0, 5, "SKIP:") == 0)
							skip = flag;
					}
					suite.skipped.push_back(run->id + " " + row.bench + " #"
						+ std::to_string(row.rep) + " " + skip);
				} else if (!Valid(row))
					suite.ignored++;
				if (spec != nullptr && row.metric == "pass" && row.hasValue && row.value == 0) {
					for (const BenchSpec& bench : spec->benches) {
						if (bench.id == row.bench && bench.gate)
							gateFailed = true;
					}
				}
			}
		}
		if (throttled)
			suiteReasons.push_back("THROTTLE");
		if (gateFailed)
			suiteReasons.push_back("GATE_FAILED");
		if (envFlag)
			suiteReasons.push_back("ENV");
		// SPEC §6.2: CLOCK_UNCHECKED blocks only for timekeeping patches or on a
		// machine without any NTP-checked run.
		if (clockSkew || (clockUnchecked && (options.timekeeping || !anyClockChecked)))
			suiteReasons.push_back("CLOCK");
		if (suite.refusal.empty() && !suiteReasons.empty())
			suite.refusal = suiteReasons[0];

		for (const auto& key : MetricKeys(all, name)) {
			MetricResult metric;
			metric.suite = name;
			metric.bench = key.first;
			metric.metric = key.second;
			const ResultRow* meta = FirstRow(all, name, key.first, key.second);
			metric.unit = meta->unit;
			metric.better = meta->better;
			metric.klass = meta->klass;
			bool untrusted = false;
			std::vector<double> pooledA, pooledB;
			std::vector<Summary> blocksA, blocksB;
			for (const RunData* run : all) {
				for (const ResultRow& row : run->rows) {
					if (row.suite == name && row.bench == key.first && row.metric == key.second)
						untrusted = untrusted || row.HasFlagPrefix("UNTRUSTED:");
				}
			}
			for (const RunData* run : a) {
				std::vector<double> values = Values(*run, name, key.first, key.second);
				pooledA.insert(pooledA.end(), values.begin(), values.end());
				if (!values.empty())
					blocksA.push_back(Summarize(values));
			}
			for (const RunData* run : b) {
				std::vector<double> values = Values(*run, name, key.first, key.second);
				pooledB.insert(pooledB.end(), values.begin(), values.end());
				if (!values.empty())
					blocksB.push_back(Summarize(values));
			}
			metric.a = Summarize(pooledA);
			metric.b = Summarize(pooledB);
			metric.blocksA = static_cast<int>(blocksA.size());
			metric.blocksB = static_cast<int>(blocksB.size());
			metric.hasGain = SignedGain(metric.a, metric.b, metric.better, &metric.gain);

			const CalibrationMetric* calibrated = haveCalibration
				? calibration.Find(key.first, key.second) : nullptr;
			std::vector<std::string>& reasons = metric.reasons;
			if (!comparison.incomparable.empty())
				reasons.push_back(comparison.incomparable);
			if (suite.refusal.compare(0, 12, "INCOMPARABLE") == 0)
				reasons.push_back(suite.refusal);
			if (metric.klass != "verdict")
				reasons.push_back("info");
			if (untrusted)
				reasons.push_back("untrusted");
			if (metric.a.n < 3 || metric.b.n < 3)
				reasons.push_back("n<3");
			int minBlocks = envVmHw ? 3 : 2;
			if (metric.blocksA < minBlocks || metric.blocksB < minBlocks)
				reasons.push_back(envVmHw ? "blocks<3" : "blocks<2");
			reasons.insert(reasons.end(), suiteReasons.begin(), suiteReasons.end());
			if (envVmEmulated)
				reasons.push_back("VM-EMULATED");
			if (calibrated == nullptr)
				reasons.push_back("uncalibrated");
			else if (calibrated->demoted)
				reasons.push_back("info (A/A spread)");

			metric.floor = std::max(2 * std::max(metric.a.spread, metric.b.spread), kFloor);
			if (calibrated != nullptr)
				metric.floor = std::max(metric.floor, calibrated->floor);
			if (envVmHw)
				metric.floor = std::max(metric.floor, kVmFloor);

			std::string prefix = envVmHw ? "VM:" : "";
			if (!reasons.empty()) {
				metric.label = reasons[0];
			} else if (!metric.hasGain || std::fabs(metric.gain) <= metric.floor) {
				metric.label = prefix + "~";
			} else {
				bool overlap = metric.a.min <= metric.b.max && metric.b.min <= metric.a.max;
				bool consistent = true;
				size_t pairs = std::min(blocksA.size(), blocksB.size());
				for (size_t k = 0; k < pairs; k++) {
					double gain;
					if (!SignedGain(blocksA[k], blocksB[k], metric.better, &gain)
						|| (gain > 0) != (metric.gain > 0) || gain == 0)
						consistent = false;
				}
				if (overlap || !consistent)
					metric.label = prefix + "?";
				else
					metric.label = prefix + (metric.gain > 0 ? "IMPROVEMENT" : "REGRESSION");
			}
			if (!comparison.identity.empty() && IsVerdictLabel(metric.label)) {
				reasons.push_back(comparison.identity.substr(0, comparison.identity.find(':')));
				metric.label = "withheld";
			}
			comparison.labels[metric.label]++;
			for (const std::string& reason : reasons)
				comparison.reasons[reason]++;
			suite.metrics.push_back(metric);
		}
		comparison.suites.push_back(suite);
	}
	return comparison;
}

}	// namespace rb
