/**
 * @file KitInfo.cpp
 * @brief Kit hashes.
 */
#include "KitInfo.h"

#include "Sha256.h"

#include <algorithm>
#include <sstream>

namespace rb {

namespace {

/** @brief "<hash>  <name>" -> name and hash; false for other lines. */
bool
SplitLine(const std::string& line, std::string* hash, std::string* name)
{
	std::istringstream fields(line);
	return static_cast<bool>(fields >> *hash >> *name);
}

}	// namespace


std::string
KitId(const std::string& kitSha256)
{
	return Sha256Hex(kitSha256).substr(0, 12);
}


std::string
SuiteKitId(const std::string& kitSha256, const std::vector<std::string>& items,
	std::vector<std::string>* missing)
{
	std::string selected;
	std::vector<std::string> found;
	std::istringstream lines(kitSha256);
	std::string line;
	while (std::getline(lines, line)) {
		std::string hash, name;
		if (SplitLine(line, &hash, &name)
			&& std::find(items.begin(), items.end(), name) != items.end()) {
			selected += line + "\n";
			found.push_back(name);
		}
	}
	missing->clear();
	for (const std::string& item : items) {
		if (std::find(found.begin(), found.end(), item) == found.end())
			missing->push_back(item);
	}
	return missing->empty() ? Sha256Hex(selected).substr(0, 12) : std::string();
}


std::string
KitItemHash(const std::string& kitSha256, const std::string& item)
{
	std::istringstream lines(kitSha256);
	std::string line;
	while (std::getline(lines, line)) {
		std::string hash, name;
		if (SplitLine(line, &hash, &name) && name == item)
			return hash;
	}
	return std::string();
}

}	// namespace rb
