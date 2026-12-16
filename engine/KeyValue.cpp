/**
 * @file KeyValue.cpp
 * @brief key=value output formatting.
 */
#include "KeyValue.h"

#include <cstdio>

namespace rb {

std::string
EscapeValue(const std::string& value)
{
	std::string escaped;
	escaped.reserve(value.size());
	for (unsigned char c : value) {
		switch (c) {
			case '\\':
				escaped += "\\\\";
				break;
			case '\n':
				escaped += "\\n";
				break;
			case '\r':
				escaped += "\\r";
				break;
			case '\t':
				escaped += "\\t";
				break;
			default:
				if (c < 0x20 || c == 0x7f) {
					char hex[5];
					snprintf(hex, sizeof(hex), "\\x%02x", c);
					escaped += hex;
				} else
					escaped += static_cast<char>(c);
		}
	}
	return escaped;
}


bool
IsValidKey(const std::string& key)
{
	if (key.empty())
		return false;
	for (unsigned char c : key) {
		if (c == '=' || c <= 0x20 || c == 0x7f)
			return false;
	}
	return true;
}


bool
KeyValueList::Add(const std::string& key, const std::string& value)
{
	if (!IsValidKey(key))
		return false;
	for (auto& item : fItems) {
		if (item.first == key) {
			item.second = value;
			return true;
		}
	}
	fItems.emplace_back(key, value);
	return true;
}


bool
KeyValueList::AddInt(const std::string& key, int64_t value)
{
	return Add(key, std::to_string(value));
}


const std::string*
KeyValueList::Find(const std::string& key) const
{
	for (const auto& item : fItems) {
		if (item.first == key)
			return &item.second;
	}
	return nullptr;
}


std::string
KeyValueList::Format() const
{
	std::string text;
	for (const auto& item : fItems) {
		text += item.first;
		text += '=';
		text += EscapeValue(item.second);
		text += '\n';
	}
	return text;
}

}	// namespace rb
