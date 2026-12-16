/**
 * @file DeviceList.h
 * @brief Parses `listdev -d` output and finds VM devices (SPEC §3.2, §3.3).
 *
 * Pure text processing so it can be tested with fixtures on any host.
 */
#ifndef RENKUBENCH_DEVICE_LIST_H
#define RENKUBENCH_DEVICE_LIST_H

#include <string>
#include <vector>

namespace rb {

/** @brief One device manager node with the attributes the engine uses. */
struct DeviceNode {
	std::string bus;			///< "device/bus", e.g. "pci"; empty if absent
	int vendor = -1;			///< "device/vendor", -1 if absent
	int device = -1;			///< "device/id", -1 if absent
	std::string compatible;		///< "fdt/compatible"; empty if absent
};

/**
 * @brief Parses the tree dump of `listdev -d`.
 *
 * Each node starts with a line `(<level>)`, followed by attribute lines
 * such as `"device/vendor" : uint16 : 6900 (0x1af4)` or
 * `"fdt/compatible" : string : "virtio,mmio"`. Unknown lines are ignored.
 */
std::vector<DeviceNode> ParseListdevDump(const std::string& text);

/** @brief PCI devices as "vvvv:dddd" (lowercase hex), in tree order. */
std::vector<std::string> PciIds(const std::vector<DeviceNode>& nodes);

/**
 * @brief Devices that indicate a VM.
 *
 * PCI vendors used only by hypervisors (virtio/Red Hat 1af4 and 1b36, QEMU
 * 1234, VMware 15ad, VirtualBox 80ee, Parallels 1ab8, Xen 5853, Hyper-V 1414)
 * and device tree nodes compatible with "virtio,mmio". Returned as e.g.
 * "pci:1af4:1000 virtio" or "fdt:virtio,mmio".
 */
std::vector<std::string> FindVmDevices(const std::vector<DeviceNode>& nodes);

}	// namespace rb

#endif	// RENKUBENCH_DEVICE_LIST_H
