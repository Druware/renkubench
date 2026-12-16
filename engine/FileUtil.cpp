/**
 * @file FileUtil.cpp
 * @brief File helpers.
 */
#include "FileUtil.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace rb {

bool
ReadFile(const std::string& path, std::string* text)
{
	text->clear();
	FILE* file = fopen(path.c_str(), "rb");
	if (file == nullptr)
		return false;
	char buffer[65536];
	size_t count;
	while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0)
		text->append(buffer, count);
	bool ok = ferror(file) == 0;
	fclose(file);
	return ok;
}


bool
WriteFile(const std::string& path, const std::string& text)
{
	std::string temporary = path + ".tmp";
	FILE* file = fopen(temporary.c_str(), "wb");
	if (file == nullptr)
		return false;
	bool ok = fwrite(text.data(), 1, text.size(), file) == text.size();
	ok = fclose(file) == 0 && ok;
	if (ok)
		ok = rename(temporary.c_str(), path.c_str()) == 0;
	if (!ok)
		unlink(temporary.c_str());
	return ok;
}


bool
AppendFile(const std::string& path, const std::string& text)
{
	FILE* file = fopen(path.c_str(), "ab");
	if (file == nullptr)
		return false;
	bool ok = fwrite(text.data(), 1, text.size(), file) == text.size();
	return fclose(file) == 0 && ok;
}


bool
MakeDirectories(const std::string& path)
{
	if (path.empty())
		return false;
	size_t pos = 0;
	while (true) {
		pos = path.find('/', pos + 1);
		std::string part = path.substr(0, pos);
		if (mkdir(part.c_str(), 0755) != 0 && errno != EEXIST)
			return false;
		if (pos == std::string::npos)
			break;
	}
	struct stat info;
	return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}


bool
IsExecutableFile(const std::string& path)
{
	struct stat info;
	return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode)
		&& access(path.c_str(), X_OK) == 0;
}


std::vector<std::string>
ListNames(const std::string& path)
{
	std::vector<std::string> names;
	DIR* dir = opendir(path.c_str());
	if (dir == nullptr)
		return names;
	while (struct dirent* entry = readdir(dir)) {
		if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
			names.push_back(entry->d_name);
	}
	closedir(dir);
	std::sort(names.begin(), names.end());
	return names;
}


bool
RemoveTree(const std::string& path)
{
	struct stat info;
	if (lstat(path.c_str(), &info) != 0)
		return errno == ENOENT;
	if (S_ISDIR(info.st_mode)) {
		bool ok = true;
		for (const std::string& name : ListNames(path))
			ok = RemoveTree(path + "/" + name) && ok;
		return rmdir(path.c_str()) == 0 && ok;
	}
	return unlink(path.c_str()) == 0;
}

}	// namespace rb
