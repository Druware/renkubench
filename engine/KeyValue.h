/**
 * @file KeyValue.h
 * @brief Ordered key=value output, one fact per line (machine-readable).
 *
 * Line format: `key=value\n`. The key is everything before the first `=`
 * and never contains `=`, spaces or control characters. The value is the
 * rest of the line; backslash, newline, carriage return, tab and other
 * control characters in it are escaped (`\\`, `\n`, `\r`, `\t`, `\xHH`),
 * so every fact stays on one line. Keys are unique within one output.
 */
#ifndef RENKUBENCH_KEY_VALUE_H
#define RENKUBENCH_KEY_VALUE_H

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rb {

/** @brief Escapes a value so it fits on one key=value line (see file comment). */
std::string EscapeValue(const std::string& value);

/** @brief True if @p key is non-empty and has no `=`, space or control character. */
bool IsValidKey(const std::string& key);

/**
 * @brief Ordered list of key=value facts.
 *
 * Adding a key that already exists replaces its value in place, which keeps
 * keys unique and the original order stable.
 */
class KeyValueList {
public:
	/** @brief Adds or replaces @p key. Invalid keys are rejected (returns false). */
	bool Add(const std::string& key, const std::string& value);

	/** @brief Adds or replaces @p key with a decimal integer. */
	bool AddInt(const std::string& key, int64_t value);

	/** @brief Returns the value of @p key, or nullptr if absent. */
	const std::string* Find(const std::string& key) const;

	/** @brief The facts in insertion order. */
	const std::vector<std::pair<std::string, std::string>>& Items() const
		{ return fItems; }

	/** @brief All facts as `key=escaped value` lines, each ending in `\n`. */
	std::string Format() const;

private:
	std::vector<std::pair<std::string, std::string>> fItems;
};

}	// namespace rb

#endif	// RENKUBENCH_KEY_VALUE_H
