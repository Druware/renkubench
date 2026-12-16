/**
 * @file Environment.cpp
 * @brief Environment detection policy (SPEC §3.3).
 */
#include "Environment.h"

namespace rb {

namespace {

/** @brief Settings use "-" for "not set" (SPEC §3.2 example). */
std::string
Unset(const std::string& value)
{
	return value == "-" ? std::string() : value;
}

}	// namespace


const char*
DetectedEnvName(DetectedEnv detected)
{
	switch (detected) {
		case DetectedEnv::kBareMetal:
			return "bare-metal";
		case DetectedEnv::kVm:
			return "vm";
		case DetectedEnv::kInconclusive:
			break;
	}
	return "inconclusive";
}


DetectedEnv
DetectEnvironment(const VmEvidence& evidence, std::string* reason)
{
	std::string why;
	DetectedEnv result;
	if (evidence.hypervisorBit == Tri::kYes || !evidence.vmDevices.empty()) {
		result = DetectedEnv::kVm;
		if (evidence.hypervisorBit == Tri::kYes)
			why = "cpuid-hypervisor-bit";
		for (const std::string& device : evidence.vmDevices) {
			if (!why.empty())
				why += "; ";
			why += "device " + device;
		}
	} else if (evidence.hypervisorBit == Tri::kNo) {
		result = DetectedEnv::kBareMetal;
		why = "cpuid-hypervisor-bit-clear";
		why += evidence.deviceScanDone ? "; no-vm-devices" : "; device-scan-failed";
	} else {
		result = DetectedEnv::kInconclusive;
		why = "no-cpuid-hypervisor-bit-on-this-arch";
		why += evidence.deviceScanDone ? "; no-vm-devices" : "; device-scan-failed";
	}
	if (reason != nullptr)
		*reason = why;
	return result;
}


EnvDecision
ResolveEnvironment(const VmEvidence& evidence, const std::string& declaredEnv,
	const std::string& declaredHypervisor,
	const std::string& declaredAcceleration)
{
	EnvDecision decision;
	decision.detected = DetectEnvironment(evidence, &decision.detectedReason);
	decision.declared = Unset(declaredEnv);

	// An unknown declared value counts as not declared.
	bool declaredVm = decision.declared == "vm";
	bool declaredBare = decision.declared == "bare-metal";

	if ((declaredBare && decision.detected == DetectedEnv::kVm)
		|| (declaredVm && decision.detected == DetectedEnv::kBareMetal))
		decision.flags.push_back("ENV_CONFLICT");

	bool isVm;
	if (declaredVm || declaredBare)
		isVm = declaredVm;
	else if (decision.detected != DetectedEnv::kInconclusive)
		isVm = decision.detected == DetectedEnv::kVm;
	else {
		decision.flags.push_back("ENV_UNDECLARED");
		decision.env = "undeclared";
		return decision;
	}

	if (!isVm) {
		decision.env = "bare-metal";
		return decision;
	}

	decision.env = Unset(declaredAcceleration) == "hw" ? "vm-hw" : "vm-emulated";
	decision.hypervisor = Unset(declaredHypervisor);
	if (decision.hypervisor.empty())
		decision.hypervisor = evidence.hypervisorVendor;
	return decision;
}

}	// namespace rb
