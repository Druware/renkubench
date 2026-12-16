/**
 * @file DeviceList.cpp
 * @brief `listdev -d` parsing and VM device matching.
 */
#include "DeviceList.h"

#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace rb {

namespace {

struct VmVendor {
	int vendor;
	const char* name;
};

const VmVendor kVmPciVendors[] = {
	{0x1af4, "virtio"},
	{0x1b36, "qemu"},
	{0x1234, "qemu-vga"},
	{0x15ad, "vmware"},
	{0x80ee, "virtualbox"},
	{0x1ab8, "parallels"},
	{0x5853, "xen"},
	{0x1414, "hyper-v"},
};


std::string
Trim(const std::string& text)
{
	size_t start = text.find_first_not_of(" \t\r");
	if (start == std::string::npos)
		return std::string();
	size_t end = text.find_last_not_of(" \t\r");
	return text.substr(start, end - start + 1);
}


/**
 * @brief Splits `"name" : type : value` into its three parts.
 * @return false if the line is not an attribute line.
 */
bool
SplitAttribute(const std::string& line, std::string* name, std::string* type,
	std::string* value)
{
	if (line.empty() || line[0] != '"')
		return false;
	size_t nameEnd = line.find('"', 1);
	if (nameEnd == std::string::npos)
		return false;
	*name = line.substr(1, nameEnd - 1);
	size_t typeStart = line.find(" : ", nameEnd);
	if (typeStart == std::string::npos)
		return false;
	typeStart += 3;
	size_t typeEnd = line.find(" : ", typeStart);
	if (typeEnd == std::string::npos)
		return false;
	*type = line.substr(typeStart, typeEnd - typeStart);
	*value = line.substr(typeEnd + 3);
	return true;
}


/** @brief `"text"` -> text; anything else unchanged. */
std::string
Unquote(const std::string& value)
{
	if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
		return value.substr(1, value.size() - 2);
	return value;
}


std::string
Hex4(int value)
{
	char buffer[8];
	snprintf(buffer, sizeof(buffer), "%04x", value & 0xffff);
	return buffer;
}

}	// namespace


std::vector<DeviceNode>
ParseListdevDump(const std::string& text)
{
	std::vector<DeviceNode> nodes;
	std::istringstream stream(text);
	std::string rawLine;
	while (std::getline(stream, rawLine)) {
		std::string line = Trim(rawLine);
		if (line.size() >= 3 && line.front() == '(' && line.back() == ')') {
			nodes.emplace_back();
			continue;
		}
		std::string name, type, value;
		if (nodes.empty() || !SplitAttribute(line, &name, &type, &value))
			continue;

		DeviceNode& node = nodes.back();
		if (name == "device/bus" && type == "string")
			node.bus = Unquote(value);
		else if (name == "fdt/compatible" && type == "string")
			node.compatible = Unquote(value);
		else if ((name == "device/vendor" || name == "device/id")
			&& type == "uint16") {
			// "6900 (0x1af4)": the decimal part comes first.
			char* end = nullptr;
			long number = strtol(value.c_str(), &end, 10);
			if (end != value.c_str()) {
				if (name == "device/vendor")
					node.vendor = static_cast<int>(number);
				else
					node.device = static_cast<int>(number);
			}
		}
	}
	return nodes;
}


std::vector<std::string>
PciIds(const std::vector<DeviceNode>& nodes)
{
	std::vector<std::string> ids;
	for (const DeviceNode& node : nodes) {
		if (node.bus == "pci" && node.vendor >= 0)
			ids.push_back(Hex4(node.vendor) + ":" + Hex4(node.device));
	}
	return ids;
}


std::vector<std::string>
FindVmDevices(const std::vector<DeviceNode>& nodes)
{
	std::vector<std::string> found;
	for (const DeviceNode& node : nodes) {
		if (node.compatible == "virtio,mmio")
			found.push_back("fdt:virtio,mmio");
		if (node.bus != "pci" || node.vendor < 0)
			continue;
		for (const VmVendor& vm : kVmPciVendors) {
			if (node.vendor == vm.vendor) {
				found.push_back("pci:" + Hex4(node.vendor) + ":"
					+ Hex4(node.device) + " " + vm.name);
				break;
			}
		}
	}
	return found;
}

}	// namespace rb
