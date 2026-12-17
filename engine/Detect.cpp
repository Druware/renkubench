/**
 * @file Detect.cpp
 * @brief Machine detection (SPEC §3.2, §3.3). Haiku only.
 */
#include "Detect.h"

#include "DeviceList.h"
#include "Environment.h"
#include "Process.h"
#include "Sha256.h"

#include <FindDirectory.h>
#include <OS.h>

#include <dirent.h>
#include <sys/stat.h>
#include <sys/utsname.h>

#include <algorithm>
#include <cstring>
#include <sstream>

#ifndef RB_VERSION
#	define RB_VERSION "unknown"
#endif

namespace rb {

namespace {

const char*
PlatformName(cpu_platform platform)
{
	switch (platform) {
		case B_CPU_x86: return "x86";
		case B_CPU_x86_64: return "x86_64";
		case B_CPU_PPC: return "ppc";
		case B_CPU_PPC_64: return "ppc64";
		case B_CPU_M68K: return "m68k";
		case B_CPU_ARM: return "arm";
		case B_CPU_ARM_64: return "arm64";
		case B_CPU_ALPHA: return "alpha";
		case B_CPU_MIPS: return "mips";
		case B_CPU_SH: return "sh";
		case B_CPU_SPARC: return "sparc";
		case B_CPU_RISC_V: return "riscv";
		default: return "unknown";
	}
}


const char*
VendorName(cpu_vendor vendor)
{
	switch (vendor) {
		case B_CPU_VENDOR_AMD: return "AMD";
		case B_CPU_VENDOR_CYRIX: return "Cyrix";
		case B_CPU_VENDOR_IDT: return "IDT";
		case B_CPU_VENDOR_INTEL: return "Intel";
		case B_CPU_VENDOR_NATIONAL_SEMICONDUCTOR: return "National Semiconductor";
		case B_CPU_VENDOR_RISE: return "Rise";
		case B_CPU_VENDOR_TRANSMETA: return "Transmeta";
		case B_CPU_VENDOR_VIA: return "VIA";
		case B_CPU_VENDOR_IBM: return "IBM";
		case B_CPU_VENDOR_MOTOROLA: return "Motorola";
		case B_CPU_VENDOR_NEC: return "NEC";
		case B_CPU_VENDOR_HYGON: return "Hygon";
		case B_CPU_VENDOR_SUN: return "Sun";
		case B_CPU_VENDOR_FUJITSU: return "Fujitsu";
		default: return "unknown";
	}
}


std::string
Join(const std::vector<std::string>& items, const char* separator)
{
	std::string joined;
	for (size_t i = 0; i < items.size(); i++) {
		if (i > 0)
			joined += separator;
		joined += items[i];
	}
	return joined;
}


std::string
Directory(directory_which which)
{
	char path[B_PATH_NAME_LENGTH];
	if (find_directory(which, -1, false, path, sizeof(path)) != B_OK)
		return std::string();
	return path;
}


bool
Exists(const std::string& path)
{
	struct stat info;
	return !path.empty() && stat(path.c_str(), &info) == 0;
}


/** @brief Sorted entry names of @p path (no "." / ".."); false if it cannot be opened. */
bool
ListDirectory(const std::string& path, std::vector<std::string>* names)
{
	names->clear();
	DIR* dir = opendir(path.c_str());
	if (dir == nullptr)
		return false;
	while (struct dirent* entry = readdir(dir)) {
		if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
			names->push_back(entry->d_name);
	}
	closedir(dir);
	std::sort(names->begin(), names->end());
	return true;
}


#if defined(__i386__) || defined(__x86_64__)
std::string
Trim(const std::string& text)
{
	size_t start = text.find_first_not_of(" \t\r\n");
	if (start == std::string::npos)
		return std::string();
	size_t end = text.find_last_not_of(" \t\r\n");
	return text.substr(start, end - start + 1);
}


/** @brief CPUID brand string (leaves 0x80000002-4), trimmed; "" if unsupported. */
std::string
CpuidBrand()
{
	cpuid_info info;
	if (get_cpuid(&info, 0x80000000, 0) != B_OK || info.regs.eax < 0x80000004)
		return std::string();
	// The brand string is in EAX, EBX, ECX, EDX order; cpuid_info.regs is
	// laid out eax, ebx, edx, ecx, so as_chars cannot be used directly.
	char brand[49];
	for (uint32 leaf = 0; leaf < 3; leaf++) {
		if (get_cpuid(&info, 0x80000002 + leaf, 0) != B_OK)
			return std::string();
		char* part = brand + 16 * leaf;
		memcpy(part, &info.regs.eax, 4);
		memcpy(part + 4, &info.regs.ebx, 4);
		memcpy(part + 8, &info.regs.ecx, 4);
		memcpy(part + 12, &info.regs.edx, 4);
	}
	brand[48] = '\0';
	return Trim(brand);
}
#endif


void
AddCpu(KeyValueList* out)
{
	system_info system;
	if (get_system_info(&system) == B_OK)
		out->AddInt("cpu.count", system.cpu_count);

	uint32 count = 0;
	get_cpu_topology_info(nullptr, &count);
	std::vector<cpu_topology_node_info> topology(count);
	if (count == 0 || get_cpu_topology_info(topology.data(), &count) != B_OK) {
		out->Add("cpu.platform", "unknown");
		return;
	}
	topology.resize(count);

	cpu_platform platform = B_CPU_UNKNOWN;
	cpu_vendor vendor = B_CPU_VENDOR_UNKNOWN;
	uint32 model = 0;
	uint64 frequency = 0;
	int packages = 0, cores = 0, threads = 0;
	for (const cpu_topology_node_info& node : topology) {
		switch (node.type) {
			case B_TOPOLOGY_ROOT:
				platform = node.data.root.platform;
				break;
			case B_TOPOLOGY_PACKAGE:
				vendor = node.data.package.vendor;
				packages++;
				break;
			case B_TOPOLOGY_CORE:
				model = node.data.core.model;
				frequency = node.data.core.default_frequency;
				cores++;
				break;
			case B_TOPOLOGY_SMT:
				threads++;
				break;
			default:
				break;
		}
	}
	out->Add("cpu.platform", PlatformName(platform));
	out->Add("cpu.vendor", VendorName(vendor));

	std::string modelName;
#if defined(__i386__) || defined(__x86_64__)
	modelName = CpuidBrand();
#endif
	// arm64 has no user-mode model register in the public API; the kernel
	// reports core model 0 there (SPEC §3.3).
	out->Add("cpu.model", modelName.empty() ? "unknown" : modelName);
	char raw[16];
	snprintf(raw, sizeof(raw), "0x%08" B_PRIx32, model);
	out->Add("cpu.model_id", raw);
	out->AddInt("cpu.topology.packages", packages);
	out->AddInt("cpu.topology.cores", cores);
	out->AddInt("cpu.topology.threads", threads);
	out->AddInt("cpu.default_frequency_mhz", frequency / 1000000);
}


void
AddMemoryAndOs(const struct utsname& name, KeyValueList* out)
{
	system_info system;
	if (get_system_info(&system) == B_OK) {
		out->AddInt("ram.bytes", static_cast<int64>(system.max_pages) * B_PAGE_SIZE);
		out->AddInt("ram.mib", static_cast<int64>(system.max_pages) * B_PAGE_SIZE
			/ (1024 * 1024));
	}

	out->Add("os.sysname", name.sysname);
	out->Add("os.release", name.release);
	out->Add("os.version", name.version);
	std::string hrev = std::string(name.version).substr(0,
		std::string(name.version).find(' '));
	out->Add("os.hrev", hrev.compare(0, 4, "hrev") == 0 ? hrev : "unknown");

	if (get_system_info(&system) == B_OK) {
		out->Add("kernel.name", system.kernel_name);
		out->Add("kernel.build_date", system.kernel_build_date);
		out->Add("kernel.build_time", system.kernel_build_time);
		out->AddInt("kernel.version", system.kernel_version);
		out->AddInt("kernel.abi", system.abi);
	}
	out->AddInt("uptime_us", system_time());
}


/** @brief True if teams named app_server and registrar are running. */
bool
DesktopUp()
{
	bool appServer = false, registrar = false;
	int32 cookie = 0;
	team_info info;
	while (get_next_team_info(&cookie, &info) == B_OK) {
		std::string args(info.args);
		std::string program = args.substr(0, args.find(' '));
		program = program.substr(program.rfind('/') + 1);
		if (program == "app_server")
			appServer = true;
		else if (program == "registrar")
			registrar = true;
	}
	return appServer && registrar;
}


void
AddDesktop(KeyValueList* out)
{
	bool up = DesktopUp();
	out->Add("desktop", up ? "up" : "down");
	if (!up) {
		out->Add("screen.mode", "unavailable");
		out->Add("screen.reason", "no-desktop");
		return;
	}

	// The CLI has no app_server connection of its own (SPEC §2.2), so the
	// mode comes from `screenmode -s`: "<width> <height> <depth> <refresh>".
	std::string text;
	int status = RunAndCapture({"screenmode", "-s"}, &text);
	std::istringstream fields(text);
	std::string width, height, depth, refresh;
	if (status == 0 && (fields >> width >> height >> depth >> refresh)) {
		out->Add("screen.mode", width + "x" + height + "x" + depth + "@" + refresh);
	} else {
		out->Add("screen.mode", "unavailable");
		out->Add("screen.reason", "screenmode-failed");
	}
}


void
AddCapabilities(KeyValueList* out)
{
	for (const char* tool : {"gcc", "7z"}) {
		std::string path = FindInPath(tool);
		out->Add(std::string("cap.") + tool, path.empty() ? "absent" : path);
	}
	// WebKitLegacy and its JavaScriptCore (SPEC §5.4.6): the haikuwebkit package installs
	// only the versioned names (libWebKitLegacy.so.1, libJavaScriptCore.so.<n>); the
	// unversioned .so link comes with haikuwebkit_devel. wklrun needs the .so.1.
	std::string webkit, javascriptcore;
	for (directory_which which : {B_SYSTEM_LIB_DIRECTORY, B_USER_LIB_DIRECTORY}) {
		std::string directory = Directory(which);
		if (webkit.empty() && Exists(directory + "/libWebKitLegacy.so.1"))
			webkit = directory + "/libWebKitLegacy.so.1";
		// The shortest libJavaScriptCore.so.<n> is the soname the library is loaded by.
		std::vector<std::string> names;
		std::string shortest;
		ListDirectory(directory, &names);
		for (const std::string& name : names) {
			if (name.compare(0, 21, "libJavaScriptCore.so.") == 0
				&& (shortest.empty() || name.size() < shortest.size()))
				shortest = name;
		}
		if (javascriptcore.empty() && !shortest.empty())
			javascriptcore = directory + "/" + shortest;
	}
	out->Add("cap.webkitlegacy", webkit.empty() ? "absent" : webkit);
	out->Add("cap.javascriptcore", javascriptcore.empty() ? "absent" : javascriptcore);
}


void
AddIdentity(const struct utsname& name, const Settings& settings,
	KeyValueList* out)
{
	std::vector<std::string> files = {
		Directory(B_SYSTEM_DIRECTORY) + "/kernel_" + name.machine,
		Directory(B_SYSTEM_LIB_DIRECTORY) + "/libroot.so",
		Directory(B_SYSTEM_LIB_DIRECTORY) + "/libbe.so",
		Directory(B_SYSTEM_SERVERS_DIRECTORY) + "/app_server",
		Directory(B_SYSTEM_DIRECTORY) + "/runtime_loader",
	};
	std::istringstream extra(settings.Get("identity_extra"));
	std::string path;
	while (extra >> path)
		files.push_back(path);

	for (const std::string& file : files) {
		std::string hex;
		out->Add("identity." + file, Sha256File(file, &hex) ? hex : "unreadable");
	}
}


void
AddPackages(const char* label, directory_which which, KeyValueList* out)
{
	std::string prefix = std::string("packages.") + label;
	std::string directory = Directory(which);
	std::vector<std::string> names, packages;
	if (!ListDirectory(directory, &names)) {
		out->Add(prefix + ".count", "unreadable");
		return;
	}
	for (const std::string& entry : names) {
		if (entry.size() > 5 && entry.compare(entry.size() - 5, 5, ".hpkg") == 0)
			packages.push_back(entry);
	}
	out->Add(prefix + ".dir", directory);
	out->AddInt(prefix + ".count", static_cast<int64>(packages.size()));
	for (size_t i = 0; i < packages.size(); i++)
		out->Add(prefix + "." + std::to_string(i + 1), packages[i]);
}


void
AddLibraryDirectories(KeyValueList* out)
{
	for (directory_which which : {B_SYSTEM_NONPACKAGED_LIB_DIRECTORY,
			B_USER_NONPACKAGED_LIB_DIRECTORY, B_USER_LIB_DIRECTORY}) {
		std::string directory = Directory(which);
		if (directory.empty())
			continue;
		std::vector<std::string> names;
		out->Add("libdir." + directory,
			ListDirectory(directory, &names) ? Join(names, " ") : "-");
	}
}


void
AddDevicesAndEnvironment(const Settings& settings, KeyValueList* out)
{
	VmEvidence evidence;

#if defined(__i386__) || defined(__x86_64__)
	cpuid_info info;
	if (get_cpuid(&info, 1, 0) == B_OK) {
		// eax_1.extended_features is ECX of leaf 1; bit 31 = hypervisor present.
		evidence.hypervisorBit = (info.eax_1.extended_features & (1u << 31)) != 0
			? Tri::kYes : Tri::kNo;
	}
	if (evidence.hypervisorBit == Tri::kYes
		&& get_cpuid(&info, 0x40000000, 0) == B_OK) {
		// Signature order is EBX, ECX, EDX; cpuid_info.regs is eax, ebx, edx, ecx.
		char vendor[13];
		memcpy(vendor, &info.regs.ebx, 4);
		memcpy(vendor + 4, &info.regs.ecx, 4);
		memcpy(vendor + 8, &info.regs.edx, 4);
		vendor[12] = '\0';
		evidence.hypervisorVendor = Trim(vendor);
	}
#endif

	std::string dump;
	std::vector<DeviceNode> nodes;
	if (RunAndCapture({"listdev", "-d"}, &dump) == 0)
		nodes = ParseListdevDump(dump);
	evidence.deviceScanDone = !nodes.empty();
	evidence.vmDevices = FindVmDevices(nodes);

	std::vector<std::string> pci = PciIds(nodes);
	out->Add("devices.scan", evidence.deviceScanDone ? "ok" : "failed");
	out->AddInt("devices.pci.count", static_cast<int64>(pci.size()));
	out->Add("devices.pci", Join(pci, " "));

	const char* bit = evidence.hypervisorBit == Tri::kYes ? "set"
		: evidence.hypervisorBit == Tri::kNo ? "clear" : "unavailable";
	out->Add("vm.cpuid_hypervisor_bit", bit);
	out->Add("vm.cpuid_vendor", evidence.hypervisorVendor);
	out->Add("vm.devices", Join(evidence.vmDevices, ", "));

	EnvDecision decision = ResolveEnvironment(evidence,
		settings.Get("environment"), settings.Get("hypervisor"),
		settings.Get("acceleration"));
	out->Add("env.detected", DetectedEnvName(decision.detected));
	out->Add("env.detected_reason", decision.detectedReason);
	out->Add("env.declared", decision.declared);
	out->Add("env", decision.env);
	out->Add("env.hypervisor", decision.hypervisor);
	out->Add("env.flags", Join(decision.flags, " "));
}


void
AddSettings(const Settings& settings, KeyValueList* out)
{
	out->Add("settings.file", settings.path);
	out->Add("settings.status", FileStatusName(settings.status));
	for (const std::string& key : Settings::KnownKeys())
		out->Add("settings." + key, settings.Get(key));
	out->Add("settings.from_file", Join(settings.KeysFromFile(), " "));
	out->Add("settings.unknown", Join(settings.UnknownKeys(), " "));
}

}	// namespace


void
DetectMachine(const Settings& settings, KeyValueList* out)
{
	struct utsname name;
	memset(&name, 0, sizeof(name));
	uname(&name);

	out->Add("detect.schema", "1");
	out->Add("detect.app_version", RB_VERSION);
	out->Add("arch", name.machine);
	AddCpu(out);
	AddMemoryAndOs(name, out);
	AddDesktop(out);
	AddCapabilities(out);
	AddIdentity(name, settings, out);
	AddPackages("system", B_SYSTEM_PACKAGES_DIRECTORY, out);
	AddPackages("user", B_USER_PACKAGES_DIRECTORY, out);
	AddLibraryDirectories(out);
	AddDevicesAndEnvironment(settings, out);
	AddSettings(settings, out);
}

}	// namespace rb
