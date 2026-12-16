/**
 * @file Lock.h
 * @brief The shared run lock (SPEC §2.3): a directory with an `owner` file.
 *
 * Same convention as the shell harnesses (`mkdir <lock>`, owner text inside),
 * so renkubench and those harnesses exclude each other.
 */
#ifndef RENKUBENCH_LOCK_H
#define RENKUBENCH_LOCK_H

#include <string>

namespace rb {

/** @brief Result of AcquireLock(). */
enum class LockResult { kAcquired, kBusy, kError };

/**
 * @brief Creates the lock directory and writes @p owner into `<path>/owner`.
 * @param holder On kBusy: the existing owner text (may be empty); on kError:
 *        the error message.
 */
LockResult AcquireLock(const std::string& path, const std::string& owner,
	std::string* holder);

/**
 * @brief Removes the lock, but only if its owner file still holds @p owner.
 * @return true if it was removed.
 */
bool ReleaseLock(const std::string& path, const std::string& owner);

}	// namespace rb

#endif	// RENKUBENCH_LOCK_H
