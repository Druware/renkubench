/**
 * @file FileUtil.h
 * @brief Small file helpers (POSIX).
 */
#ifndef RENKUBENCH_FILE_UTIL_H
#define RENKUBENCH_FILE_UTIL_H

#include <string>
#include <vector>

namespace rb {

/** @brief Reads a whole file; false if it cannot be read. */
bool ReadFile(const std::string& path, std::string* text);

/** @brief Writes @p text to a temporary file and renames it over @p path. */
bool WriteFile(const std::string& path, const std::string& text);

/** @brief Appends @p text to @p path (created if missing). */
bool AppendFile(const std::string& path, const std::string& text);

/** @brief mkdir -p. */
bool MakeDirectories(const std::string& path);

/** @brief True if @p path is a regular file with an execute bit and access(X_OK). */
bool IsExecutableFile(const std::string& path);

/** @brief Sorted names in @p path (no "." / ".."); empty if it cannot be read. */
std::vector<std::string> ListNames(const std::string& path);

/** @brief rm -r of @p path (files and directories; symlinks are not followed). */
bool RemoveTree(const std::string& path);

}	// namespace rb

#endif	// RENKUBENCH_FILE_UTIL_H
