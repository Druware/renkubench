/**
 * @file Lock.cpp
 * @brief Directory lock.
 */
#include "Lock.h"

#include "FileUtil.h"

#include <cerrno>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

namespace rb {

LockResult
AcquireLock(const std::string& path, const std::string& owner, std::string* holder)
{
	holder->clear();
	if (mkdir(path.c_str(), 0755) != 0) {
		if (errno == EEXIST) {
			ReadFile(path + "/owner", holder);
			while (!holder->empty() && holder->back() == '\n')
				holder->pop_back();
			return LockResult::kBusy;
		}
		*holder = path + ": " + strerror(errno);
		return LockResult::kError;
	}
	if (!WriteFile(path + "/owner", owner + "\n")) {
		*holder = path + "/owner: cannot write";
		rmdir(path.c_str());
		return LockResult::kError;
	}
	return LockResult::kAcquired;
}


bool
ReleaseLock(const std::string& path, const std::string& owner)
{
	std::string current;
	if (!ReadFile(path + "/owner", &current) || current != owner + "\n")
		return false;
	return unlink((path + "/owner").c_str()) == 0 && rmdir(path.c_str()) == 0;
}

}	// namespace rb
