/**
 * @file test_engine.cpp
 * @brief Tests for the testable engine parts. No test framework (SPEC §10).
 *
 * Portable tests (SHA-256, key=value formatting, environment policy,
 * listdev parsing, settings interpretation) run on any host. Tests that
 * need libroot (driver_settings parsing, a detection smoke test) are built
 * on Haiku only. Stage 2 tests are in test_stage2.cpp.
 * Usage: renkubench_tests [<fixture dir>]. Exit status 0 if all checks pass, 1 otherwise.
 */
#include "DeviceList.h"
#include "Environment.h"
#include "KeyValue.h"
#include "Settings.h"
#include "Sha256.h"

#ifdef __HAIKU__
#	include "Detect.h"
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

#include "TestCheck.h"

int gChecks = 0;
int gFailures = 0;


void
Check(bool ok, const char* expression, const char* file, int line)
{
	gChecks++;
	if (!ok) {
		gFailures++;
		fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expression);
	}
}


namespace {


void
TestSha256()
{
	CHECK(rb::Sha256Hex("")
		== "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	CHECK(rb::Sha256Hex("abc")
		== "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	CHECK(rb::Sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")
		== "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
	CHECK(rb::Sha256Hex(std::string(1000000, 'a'))
		== "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

	// Incremental updates across block boundaries give the same result.
	std::string data(1000, 'x');
	for (size_t i = 0; i < data.size(); i++)
		data[i] = static_cast<char>('a' + i % 26);
	rb::Sha256 hash;
	for (size_t offset = 0; offset < data.size(); offset += 63)
		hash.Update(data.data() + offset, std::min<size_t>(63, data.size() - offset));
	CHECK(hash.FinishHex() == rb::Sha256Hex(data));

	// File hashing matches string hashing; a missing file is an error.
	char path[] = "/tmp/rb_test_sha256_XXXXXX";
	int fd = mkstemp(path);
	CHECK(fd >= 0);
	if (fd >= 0) {
		CHECK(write(fd, data.data(), data.size()) == static_cast<ssize_t>(data.size()));
		close(fd);
		std::string hex;
		CHECK(rb::Sha256File(path, &hex));
		CHECK(hex == rb::Sha256Hex(data));
		unlink(path);
		CHECK(!rb::Sha256File(path, &hex));
	}
}


void
TestKeyValue()
{
	CHECK(rb::EscapeValue("plain text") == "plain text");
	CHECK(rb::EscapeValue("a\nb\tc\\d\re") == "a\\nb\\tc\\\\d\\re");
	CHECK(rb::EscapeValue(std::string("x\x01y", 3)) == "x\\x01y");

	CHECK(rb::IsValidKey("identity./boot/system/lib/libroot.so"));
	CHECK(!rb::IsValidKey(""));
	CHECK(!rb::IsValidKey("a=b"));
	CHECK(!rb::IsValidKey("a b"));

	rb::KeyValueList list;
	CHECK(list.Add("arch", "arm64"));
	CHECK(list.AddInt("cpu.count", 4));
	CHECK(list.Add("notes", "line1\nline2"));
	CHECK(!list.Add("bad key", "x"));
	CHECK(list.Add("arch", "x86_64"));	// replaces, keeps position
	CHECK(list.Format() == "arch=x86_64\ncpu.count=4\nnotes=line1\\nline2\n");
	CHECK(list.Find("cpu.count") != nullptr && *list.Find("cpu.count") == "4");
	CHECK(list.Find("missing") == nullptr);
}


void
TestEnvironment()
{
	using rb::DetectedEnv;
	using rb::Tri;

	// arm64 bare metal: no CPUID, no virtio -> inconclusive; needs a declaration.
	rb::VmEvidence arm;
	arm.deviceScanDone = true;
	rb::EnvDecision d = rb::ResolveEnvironment(arm, "", "", "");
	CHECK(d.detected == DetectedEnv::kInconclusive);
	CHECK(d.env == "undeclared");
	CHECK(d.flags.size() == 1 && d.flags[0] == "ENV_UNDECLARED");

	d = rb::ResolveEnvironment(arm, "bare-metal", "-", "-");
	CHECK(d.env == "bare-metal" && d.flags.empty());

	// "-" means unset.
	d = rb::ResolveEnvironment(arm, "-", "", "");
	CHECK(d.env == "undeclared");

	// arm64 VM with virtio-mmio: detected VM; acceleration decides hw/emulated.
	rb::VmEvidence armVm = arm;
	armVm.vmDevices.push_back("fdt:virtio,mmio");
	d = rb::ResolveEnvironment(armVm, "", "", "");
	CHECK(d.detected == DetectedEnv::kVm);
	CHECK(d.env == "vm-emulated" && d.flags.empty());
	d = rb::ResolveEnvironment(armVm, "vm", "qemu", "hw");
	CHECK(d.env == "vm-hw" && d.hypervisor == "qemu" && d.flags.empty());
	d = rb::ResolveEnvironment(armVm, "bare-metal", "", "");
	CHECK(d.flags.size() == 1 && d.flags[0] == "ENV_CONFLICT");
	CHECK(d.env == "bare-metal");

	// x86_64: the hypervisor bit decides both ways.
	rb::VmEvidence x86;
	x86.hypervisorBit = Tri::kNo;
	x86.deviceScanDone = true;
	d = rb::ResolveEnvironment(x86, "", "", "");
	CHECK(d.detected == DetectedEnv::kBareMetal && d.env == "bare-metal");
	CHECK(d.detectedReason == "cpuid-hypervisor-bit-clear; no-vm-devices");
	d = rb::ResolveEnvironment(x86, "vm", "", "hw");
	CHECK(d.flags.size() == 1 && d.flags[0] == "ENV_CONFLICT");

	rb::VmEvidence x86Vm;
	x86Vm.hypervisorBit = Tri::kYes;
	x86Vm.hypervisorVendor = "TCGTCGTCGTCG";
	d = rb::ResolveEnvironment(x86Vm, "", "", "");
	CHECK(d.detected == DetectedEnv::kVm && d.env == "vm-emulated");
	CHECK(d.hypervisor == "TCGTCGTCGTCG");
	CHECK(d.detectedReason.find("cpuid-hypervisor-bit") == 0);

	// Device scan failure is reported in the reason.
	std::string reason;
	rb::VmEvidence none;
	CHECK(rb::DetectEnvironment(none, &reason) == DetectedEnv::kInconclusive);
	CHECK(reason.find("device-scan-failed") != std::string::npos);
}


void
TestDeviceList()
{
	// Shape of `listdev -d` output (src/bin/listdev/listdev.cpp, dump_device).
	const char* dump =
		"(0)\n"
		"\"device/pretty name\" : string : \"Devices Root\"\n"
		"   (1)\n"
		"   \"device/bus\" : string : \"pci\"\n"
		"   \"device/vendor\" : uint16 : 32902 (0x8086)\n"
		"   \"device/id\" : uint16 : 4663 (0x1237)\n"
		"   (1)\n"
		"   \"device/bus\" : string : \"pci\"\n"
		"   \"device/vendor\" : uint16 : 6900 (0x1af4)\n"
		"   \"device/id\" : uint16 : 4096 (0x1000)\n"
		"   \"device/type\" : uint16 : 2 (0x2)\n"
		"      (2)\n"
		"      \"fdt/compatible\" : string : \"virtio,mmio\"\n"
		"      \"fdt/name\" : string : \"virtio_mmio@a000000\"\n"
		"   (1)\n"
		"   \"device/bus\" : string : \"usb\"\n"
		"   \"device/vendor\" : uint16 : 6900 (0x1af4)\n"
		"   \"device/id\" : uint16 : 1 (0x1)\n"
		"   \"raw thing\" : raw (2 bytes) : 01 02 \n";
	std::vector<rb::DeviceNode> nodes = rb::ParseListdevDump(dump);
	CHECK(nodes.size() == 5);
	if (nodes.size() == 5) {
		CHECK(nodes[1].bus == "pci" && nodes[1].vendor == 0x8086
			&& nodes[1].device == 0x1237);
		CHECK(nodes[3].compatible == "virtio,mmio");
	}

	std::vector<std::string> pci = rb::PciIds(nodes);
	CHECK(pci.size() == 2 && pci[0] == "8086:1237" && pci[1] == "1af4:1000");

	// The USB node with vendor 0x1af4 is not a PCI device and must not count.
	std::vector<std::string> vm = rb::FindVmDevices(nodes);
	CHECK(vm.size() == 2);
	if (vm.size() == 2) {
		CHECK(vm[0] == "pci:1af4:1000 virtio");
		CHECK(vm[1] == "fdt:virtio,mmio");
	}

	CHECK(rb::ParseListdevDump("").empty());
	CHECK(rb::FindVmDevices(rb::ParseListdevDump("(0)\n")).empty());
}


void
TestSettingsModel()
{
	rb::Settings defaults;
	CHECK(defaults.Get("run_root") == "/boot/home/RenkuBench");
	CHECK(defaults.Get("lock") == "/boot/home/bench.lock");
	CHECK(defaults.Get("ntp_server") == "pool.ntp.org");
	CHECK(defaults.Get("limits.idle_min_pct") == "95");
	CHECK(defaults.Get("machine_name").empty());

	rb::SettingsMap map = {
		{"machine_name", "pi4-example"},
		{"limits", ""},
		{"limits.idle_min_pct", "90"},
		{"machine_nmae", "typo"},
	};
	rb::Settings settings = rb::Settings::FromMap(map);
	CHECK(settings.Get("machine_name") == "pi4-example");
	CHECK(settings.Get("limits.idle_min_pct") == "90");
	CHECK(settings.Get("limits.sentinel_drift_max") == "0.02");
	CHECK(settings.UnknownKeys().size() == 1
		&& settings.UnknownKeys()[0] == "machine_nmae");
	std::vector<std::string> fromFile = settings.KeysFromFile();
	CHECK(fromFile.size() == 2 && fromFile[0] == "machine_name"
		&& fromFile[1] == "limits.idle_min_pct");
}


#ifdef __HAIKU__
void
TestDriverSettings()
{
	// The SPEC §3.2 example, parsed by libroot.
	const char* text =
		"# example\n"
		"machine_name    pi4-example        # stable name\n"
		"environment     bare-metal\n"
		"hypervisor      -\n"
		"notes           \"Record the cooling setup.\"\n"
		"quirks          uefi-nvstore-fill draw-bimodal-by-uptime\n"
		"foreign         \"perf780/gap|whatif|bench\\\\.sh\"\n"
		"identity_extra  /boot/system/add-ons/kernel/busses/mmc/bcm2711_emmc2\n"
		"limits {\n"
		"    sentinel_drift_max  0.03\n"
		"    idle_min_pct        95\n"
		"}\n";
	rb::SettingsMap map;
	CHECK(rb::ParseDriverSettingsText(text, &map));
	rb::Settings settings = rb::Settings::FromMap(map);
	CHECK(settings.Get("machine_name") == "pi4-example");
	CHECK(settings.Get("environment") == "bare-metal");
	CHECK(settings.Get("hypervisor") == "-");
	CHECK(settings.Get("notes") == "Record the cooling setup.");
	CHECK(settings.Get("quirks") == "uefi-nvstore-fill draw-bimodal-by-uptime");
	CHECK(settings.Get("foreign") == "perf780/gap|whatif|bench\\.sh");
	CHECK(settings.Get("limits.sentinel_drift_max") == "0.03");
	CHECK(settings.Get("run_root") == "/boot/home/RenkuBench");
	CHECK(settings.UnknownKeys().empty());
	if (settings.Get("foreign") != "perf780/gap|whatif|bench\\.sh")
		fprintf(stderr, "  foreign = '%s'\n", settings.Get("foreign").c_str());
}


void
TestDetectSmoke()
{
	rb::Settings settings;
	rb::KeyValueList facts;
	rb::DetectMachine(settings, &facts);
	for (const char* key : {"arch", "cpu.count", "cpu.platform", "ram.bytes",
			"os.version", "desktop", "screen.mode", "devices.scan",
			"vm.cpuid_hypervisor_bit", "env.detected", "env", "settings.run_root",
			"packages.system.count"}) {
		const std::string* value = facts.Find(key);
		CHECK(value != nullptr);
		if (value == nullptr)
			fprintf(stderr, "  missing key %s\n", key);
	}
	const std::string* count = facts.Find("cpu.count");
	CHECK(count != nullptr && atoi(count->c_str()) > 0);
	for (const auto& item : facts.Items())
		CHECK(rb::IsValidKey(item.first));
}
#endif

}	// namespace


int
main(int argc, char** argv)
{
	// Fixture directory: first argument, default tests/fixtures (run from the repo root).
	std::string fixtures = argc > 1 ? argv[1] : "tests/fixtures";
	TestSha256();
	TestKeyValue();
	TestEnvironment();
	TestDeviceList();
	TestSettingsModel();
	RunStage2Tests(fixtures);
	RunStage3Tests(fixtures);
	RunStage4Tests();
	RunStage5Tests(fixtures);
	RunStage6Tests(fixtures);
#ifdef __HAIKU__
	TestDriverSettings();
	TestDetectSmoke();
#endif
	printf("%d checks, %d failures\n", gChecks, gFailures);
	return gFailures == 0 ? 0 : 1;
}
