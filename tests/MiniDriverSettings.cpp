/**
 * @file MiniDriverSettings.cpp
 * @brief Test support: a reader for the driver_settings subset the suite manifests use.
 *
 * The engine parses manifests with libroot (DriverSettings.cpp). This reader
 * exists only so the host-side tests can load the shipped manifests; on
 * Haiku the tests check that it yields the same tree as libroot for every
 * shipped manifest. Subset: words (bare, "double" or 'single' quoted, with
 * backslash escapes), parameters ended by newline or ';', '#' comments,
 * '{ ... }' children.
 */
#include "Settings.h"

#include <cctype>
#include <string>

namespace rb {

namespace {

class MiniReader {
public:
	explicit MiniReader(const std::string& text) : fText(text) {}

	bool Parse(SettingsNode* root)
	{
		*root = SettingsNode();
		return _Level(&root->children, 0) && fPos >= fText.size();
	}

private:
	bool _End() const { return fPos >= fText.size(); }

	void _SkipComment()
	{
		while (!_End() && fText[fPos] != '\n')
			fPos++;
	}

	bool _Word(std::string* word)
	{
		word->clear();
		if (_End())
			return false;
		char quote = 0;
		if (fText[fPos] == '"' || fText[fPos] == '\'')
			quote = fText[fPos++];
		while (!_End()) {
			char c = fText[fPos];
			if (quote != 0 && c == quote) {
				fPos++;
				return true;
			}
			if (quote == 0 && (isspace(static_cast<unsigned char>(c)) || c == ';' || c == '{'
					|| c == '}' || c == '#'))
				return !word->empty();
			if (c == '\\' && fPos + 1 < fText.size()) {
				*word += fText[fPos + 1];
				fPos += 2;
				continue;
			}
			*word += c;
			fPos++;
		}
		return quote == 0 && !word->empty();
	}

	bool _Level(std::vector<SettingsNode>* nodes, int level)
	{
		while (true) {
			while (!_End() && (isspace(static_cast<unsigned char>(fText[fPos]))
					|| fText[fPos] == ';'))
				fPos++;
			if (_End())
				return level == 0;
			if (fText[fPos] == '#') {
				_SkipComment();
				continue;
			}
			if (fText[fPos] == '}') {
				if (level == 0)
					return false;
				fPos++;
				return true;
			}
			SettingsNode node;
			if (!_Word(&node.name))
				return false;
			// Values until the end of the parameter.
			while (true) {
				while (!_End() && (fText[fPos] == ' ' || fText[fPos] == '\t'))
					fPos++;
				if (_End() || fText[fPos] == '\n' || fText[fPos] == ';' || fText[fPos] == '}')
					break;
				if (fText[fPos] == '#') {
					_SkipComment();
					break;
				}
				if (fText[fPos] == '{') {
					fPos++;
					if (!_Level(&node.children, level + 1))
						return false;
					break;
				}
				std::string value;
				if (!_Word(&value))
					return false;
				node.values.push_back(value);
			}
			nodes->push_back(node);
		}
	}

	const std::string& fText;
	size_t fPos = 0;
};

}	// namespace


/** @brief Test-only parse of manifest text (see file comment). */
bool
MiniParseDriverSettings(const std::string& text, SettingsNode* root)
{
	MiniReader reader(text);
	return reader.Parse(root);
}

}	// namespace rb
