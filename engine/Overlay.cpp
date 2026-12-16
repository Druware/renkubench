/**
 * @file Overlay.cpp
 * @brief Overlay library path and probe evaluation.
 */
#include "Overlay.h"

#include "FileUtil.h"
#include "Sha256.h"

#include <sstream>

namespace rb {

const char*
DefaultLibraryPath()
{
	return "%A/lib:/boot/home/config/non-packaged/lib:/boot/home/config/lib"
		":/boot/system/non-packaged/lib:/boot/system/lib";
}


std::string
OverlayLibraryPath(const std::string& overlayDir, const char* current)
{
	return overlayDir + ":" + (current != nullptr && current[0] != '\0'
		? std::string(current) : std::string(DefaultLibraryPath()));
}


std::vector<std::string>
OverlayLibraryNames(const std::string& dir)
{
	std::vector<std::string> names;
	for (const std::string& name : ListNames(dir)) {
		if (name.compare(0, 3, "lib") == 0 && name.find(".so") != std::string::npos)
			names.push_back(name);
	}
	return names;
}


std::map<std::string, std::string>
ParseProbeOutput(const std::string& text)
{
	std::map<std::string, std::string> mapped;
	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line)) {
		if (line.compare(0, 6, "image ") != 0)
			continue;
		std::string path = line.substr(6);
		std::string name = path.substr(path.rfind('/') + 1);
		if (mapped.count(name) == 0)
			mapped[name] = path;
	}
	return mapped;
}


OverlayCheck
EvaluateProbe(const std::vector<std::string>& names,
	const std::map<std::string, std::string>& mapped, const std::string& overlayDir,
	const std::string& side, std::string (*resolve)(const std::string&))
{
	OverlayCheck check;
	check.applied = !names.empty();
	if (names.empty())
		check.problem = "no libraries (lib*.so*) in the overlay directory";
	std::string prefix = overlayDir + "/";
	for (const std::string& name : names) {
		OverlayLibrary library;
		library.name = name;
		auto found = mapped.find(name);
		if (found != mapped.end()) {
			library.path = found->second;
			std::string real = resolve != nullptr ? resolve(found->second) : found->second;
			if (real.empty())
				real = found->second;
			library.fromOverlay = real.compare(0, prefix.size(), prefix) == 0;
			Sha256File(found->second, &library.sha256);
		}
		std::string problem;
		if (library.path.empty())
			problem = name + " was not mapped by the probe";
		else if (side == "B" && !library.fromOverlay)
			problem = name + " came from " + library.path + ", not from the overlay";
		else if (side != "B" && library.fromOverlay)
			problem = name + " came from the overlay on side " + side;
		if (!problem.empty()) {
			check.applied = false;
			if (check.problem.empty())
				check.problem = problem;
		}
		check.libraries.push_back(library);
	}
	return check;
}

}	// namespace rb
