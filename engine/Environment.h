/**
 * @file Environment.h
 * @brief Bare metal vs VM: detection from inside plus the declared settings (SPEC §3.3).
 *
 * Pure logic, no Haiku calls: the evidence is gathered by Detect.cpp and the
 * decision is made here, so it can be tested on any host.
 */
#ifndef RENKUBENCH_ENVIRONMENT_H
#define RENKUBENCH_ENVIRONMENT_H

#include <string>
#include <vector>

namespace rb {

/** @brief Three-valued fact: not measurable here, false, or true. */
enum class Tri { kUnknown, kNo, kYes };

/** @brief What the machine found out about itself (SPEC §3.3 table). */
struct VmEvidence {
	/** x86 CPUID leaf 1 ECX bit 31; kUnknown on architectures without it. */
	Tri hypervisorBit = Tri::kUnknown;
	/** CPUID leaf 0x40000000 vendor signature, verbatim (x86 only, may be empty). */
	std::string hypervisorVendor;
	/** True if the device scan (`listdev -d`) ran and was parsed. */
	bool deviceScanDone = false;
	/** Devices that indicate a VM, e.g. "pci:1af4:1000 virtio". */
	std::vector<std::string> vmDevices;
};

/** @brief Result of detection alone. */
enum class DetectedEnv { kBareMetal, kVm, kInconclusive };

/** @brief Detection combined with the settings file. */
struct EnvDecision {
	DetectedEnv detected = DetectedEnv::kInconclusive;
	/** Why detection decided as it did. */
	std::string detectedReason;
	/** `environment` from settings, verbatim ("" if unset). */
	std::string declared;
	/** Effective env label: bare-metal, vm-hw, vm-emulated, or undeclared. */
	std::string env;
	/** Hypervisor name: declared, else the detected CPUID vendor, else "". */
	std::string hypervisor;
	/** ENV_CONFLICT and/or ENV_UNDECLARED. */
	std::vector<std::string> flags;
};

/** @brief "bare-metal", "vm" or "inconclusive". */
const char* DetectedEnvName(DetectedEnv detected);

/**
 * @brief Decides from evidence only.
 *
 * VM if the hypervisor bit is set or a VM device was found; bare metal if
 * the hypervisor bit is known to be clear and no VM device was found;
 * otherwise inconclusive (e.g. arm64 without virtio devices).
 */
DetectedEnv DetectEnvironment(const VmEvidence& evidence, std::string* reason);

/**
 * @brief Combines detection with the declared settings (SPEC §3.3 policy).
 * @param evidence Detected facts.
 * @param declaredEnv `environment` setting: "bare-metal", "vm", "" or "-" (unset).
 * @param declaredHypervisor `hypervisor` setting ("" or "-" if unset).
 * @param declaredAcceleration `acceleration` setting: "hw", "emulated", "" or "-".
 *
 * Conflicting detection and declaration gives ENV_CONFLICT; inconclusive
 * detection without a declaration gives ENV_UNDECLARED (env "undeclared").
 * A VM without `acceleration hw` is vm-emulated.
 */
EnvDecision ResolveEnvironment(const VmEvidence& evidence,
	const std::string& declaredEnv, const std::string& declaredHypervisor,
	const std::string& declaredAcceleration);

}	// namespace rb

#endif	// RENKUBENCH_ENVIRONMENT_H
