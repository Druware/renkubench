/**
 * @file main.cpp
 * @brief renkubench command line front end (SPEC §2.2).
 *
 * Stage 1 commands: `--version` and `detect`. No BApplication, no window.
 */
#include "Detect.h"
#include "KeyValue.h"
#include "Settings.h"

#include <cstdio>
#include <cstring>

#ifndef RB_VERSION
#	define RB_VERSION "unknown"
#endif

namespace {

void
PrintUsage(FILE* stream)
{
	fprintf(stream,
		"usage: renkubench <command>\n"
		"\n"
		"commands:\n"
		"  detect      print detected machine facts and settings as key=value lines\n"
		"  --version   print the version\n");
}

}	// namespace


int
main(int argc, char** argv)
{
	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		printf("renkubench %s\n", RB_VERSION);
		return 0;
	}
	if (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
		PrintUsage(stdout);
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "detect") == 0) {
		rb::Settings settings = rb::LoadSettings();
		rb::KeyValueList facts;
		rb::DetectMachine(settings, &facts);
		fputs(facts.Format().c_str(), stdout);
		return 0;
	}
	PrintUsage(stderr);
	return 2;
}
