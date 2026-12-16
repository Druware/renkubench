/**
 * @file Json.h
 * @brief Minimal JSON reader for the engine's own files (SPEC §10: no JSON library).
 *
 * Reads results.jsonl rows (schema 1 of the Pi shell harness and schema 2),
 * run.json and nothing else in particular: objects, arrays, strings (with
 * \uXXXX escapes, BMP only), numbers, true/false/null. Object member order is
 * kept.
 */
#ifndef RENKUBENCH_JSON_H
#define RENKUBENCH_JSON_H

#include <string>
#include <utility>
#include <vector>

namespace rb {

/** @brief A parsed JSON value. */
struct JsonValue {
	enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };

	Type type = Type::kNull;
	bool boolean = false;
	double number = 0;
	std::string string;
	std::vector<JsonValue> array;
	std::vector<std::pair<std::string, JsonValue>> object;

	/** @brief Member @p key of an object, or nullptr. */
	const JsonValue* Get(const std::string& key) const;
	/** @brief String member, or @p fallback if absent or not a string. */
	std::string String(const std::string& key, const std::string& fallback = "") const;
	/** @brief Number member, or @p fallback if absent or not a number. */
	double Number(const std::string& key, double fallback = 0) const;
	bool IsNull() const { return type == Type::kNull; }
};

/**
 * @brief Parses one JSON text.
 * @return false with @p error set (including the byte offset) on bad input.
 */
bool ParseJson(const std::string& text, JsonValue* value, std::string* error);

}	// namespace rb

#endif	// RENKUBENCH_JSON_H
