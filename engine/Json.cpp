/**
 * @file Json.cpp
 * @brief Recursive-descent JSON reader.
 */
#include "Json.h"

#include <cctype>
#include <cstdlib>
#include <cstring>

namespace rb {

namespace {

class Reader {
public:
	explicit Reader(const std::string& text) : fText(text) {}

	bool Parse(JsonValue* value, std::string* error)
	{
		bool ok = _Value(value, 0) && (_Space(), fPos == fText.size());
		if (!ok)
			*error = (fError.empty() ? std::string("unexpected text") : fError)
				+ " at offset " + std::to_string(fPos);
		return ok;
	}

private:
	void _Space()
	{
		while (fPos < fText.size() && isspace(static_cast<unsigned char>(fText[fPos])))
			fPos++;
	}

	bool _Fail(const char* message)
	{
		if (fError.empty())
			fError = message;
		return false;
	}

	bool _Literal(const char* word)
	{
		size_t length = strlen(word);
		if (fText.compare(fPos, length, word) != 0)
			return _Fail("bad literal");
		fPos += length;
		return true;
	}

	bool _Value(JsonValue* value, int depth)
	{
		if (depth > 64)
			return _Fail("nesting too deep");
		_Space();
		if (fPos >= fText.size())
			return _Fail("unexpected end");
		char c = fText[fPos];
		*value = JsonValue();
		switch (c) {
			case '{':
				return _Object(value, depth);
			case '[':
				return _Array(value, depth);
			case '"':
				value->type = JsonValue::Type::kString;
				return _String(&value->string);
			case 't':
				value->type = JsonValue::Type::kBool;
				value->boolean = true;
				return _Literal("true");
			case 'f':
				value->type = JsonValue::Type::kBool;
				return _Literal("false");
			case 'n':
				return _Literal("null");
			default:
				return _Number(value);
		}
	}

	bool _Object(JsonValue* value, int depth)
	{
		value->type = JsonValue::Type::kObject;
		fPos++;
		_Space();
		if (fPos < fText.size() && fText[fPos] == '}') {
			fPos++;
			return true;
		}
		while (true) {
			_Space();
			std::string key;
			if (fPos >= fText.size() || fText[fPos] != '"' || !_String(&key))
				return _Fail("expected a member name");
			_Space();
			if (fPos >= fText.size() || fText[fPos] != ':')
				return _Fail("expected ':'");
			fPos++;
			JsonValue member;
			if (!_Value(&member, depth + 1))
				return false;
			value->object.emplace_back(key, member);
			_Space();
			if (fPos < fText.size() && fText[fPos] == ',') {
				fPos++;
				continue;
			}
			if (fPos < fText.size() && fText[fPos] == '}') {
				fPos++;
				return true;
			}
			return _Fail("expected ',' or '}'");
		}
	}

	bool _Array(JsonValue* value, int depth)
	{
		value->type = JsonValue::Type::kArray;
		fPos++;
		_Space();
		if (fPos < fText.size() && fText[fPos] == ']') {
			fPos++;
			return true;
		}
		while (true) {
			JsonValue element;
			if (!_Value(&element, depth + 1))
				return false;
			value->array.push_back(element);
			_Space();
			if (fPos < fText.size() && fText[fPos] == ',') {
				fPos++;
				continue;
			}
			if (fPos < fText.size() && fText[fPos] == ']') {
				fPos++;
				return true;
			}
			return _Fail("expected ',' or ']'");
		}
	}

	static void _Utf8(unsigned code, std::string* out)
	{
		if (code < 0x80) {
			*out += static_cast<char>(code);
		} else if (code < 0x800) {
			*out += static_cast<char>(0xc0 | (code >> 6));
			*out += static_cast<char>(0x80 | (code & 0x3f));
		} else {
			*out += static_cast<char>(0xe0 | (code >> 12));
			*out += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
			*out += static_cast<char>(0x80 | (code & 0x3f));
		}
	}

	bool _String(std::string* out)
	{
		fPos++;
		out->clear();
		while (fPos < fText.size()) {
			char c = fText[fPos++];
			if (c == '"')
				return true;
			if (static_cast<unsigned char>(c) < 0x20)
				return _Fail("control character in string");
			if (c != '\\') {
				*out += c;
				continue;
			}
			if (fPos >= fText.size())
				break;
			char escape = fText[fPos++];
			switch (escape) {
				case '"': *out += '"'; break;
				case '\\': *out += '\\'; break;
				case '/': *out += '/'; break;
				case 'b': *out += '\b'; break;
				case 'f': *out += '\f'; break;
				case 'n': *out += '\n'; break;
				case 'r': *out += '\r'; break;
				case 't': *out += '\t'; break;
				case 'u': {
					if (fPos + 4 > fText.size())
						return _Fail("short \\u escape");
					unsigned code = 0;
					for (int i = 0; i < 4; i++) {
						char h = fText[fPos++];
						code <<= 4;
						if (h >= '0' && h <= '9')
							code |= h - '0';
						else if (h >= 'a' && h <= 'f')
							code |= h - 'a' + 10;
						else if (h >= 'A' && h <= 'F')
							code |= h - 'A' + 10;
						else
							return _Fail("bad \\u escape");
					}
					_Utf8(code, out);
					break;
				}
				default:
					return _Fail("bad escape");
			}
		}
		return _Fail("unterminated string");
	}

	bool _Number(JsonValue* value)
	{
		size_t start = fPos;
		if (fPos < fText.size() && fText[fPos] == '-')
			fPos++;
		bool digits = false;
		while (fPos < fText.size() && (isdigit(static_cast<unsigned char>(fText[fPos]))
				|| fText[fPos] == '.' || fText[fPos] == 'e' || fText[fPos] == 'E'
				|| fText[fPos] == '+' || fText[fPos] == '-')) {
			digits = digits || isdigit(static_cast<unsigned char>(fText[fPos]));
			fPos++;
		}
		if (!digits)
			return _Fail("expected a value");
		std::string token = fText.substr(start, fPos - start);
		char* end = nullptr;
		value->number = strtod(token.c_str(), &end);
		if (end != token.c_str() + token.size())
			return _Fail("bad number");
		value->type = JsonValue::Type::kNumber;
		return true;
	}

	const std::string& fText;
	size_t fPos = 0;
	std::string fError;
};

}	// namespace


const JsonValue*
JsonValue::Get(const std::string& key) const
{
	for (const auto& member : object) {
		if (member.first == key)
			return &member.second;
	}
	return nullptr;
}


std::string
JsonValue::String(const std::string& key, const std::string& fallback) const
{
	const JsonValue* member = Get(key);
	return member != nullptr && member->type == Type::kString ? member->string : fallback;
}


double
JsonValue::Number(const std::string& key, double fallback) const
{
	const JsonValue* member = Get(key);
	return member != nullptr && member->type == Type::kNumber ? member->number : fallback;
}


bool
ParseJson(const std::string& text, JsonValue* value, std::string* error)
{
	Reader reader(text);
	return reader.Parse(value, error);
}

}	// namespace rb
