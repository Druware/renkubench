/**
 * @file main.cpp
 * @brief renkubench command line front end (SPEC §2.2).
 *
 * Commands: `--version`, `detect`, `run`. No BApplication, no window.
 */
#include "Detect.h"
#include "FileUtil.h"
#include "KeyValue.h"
#include "Manifest.h"
#include "Platform.h"
#include "Run.h"
#include "Runner.h"
#include "Settings.h"

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <sstream>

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
		"  run --suites <s1,s2,...> --tier <smoke|quick|full> --label <label> [--quiet]\n"
		"              run benchmark suites; results in <run_root>/runs/<runid>/\n"
		"  run --resume <runid> [--quiet]\n"
		"              continue an interrupted run (same boot only)\n"
		"  --version   print the version\n"
		"\n"
		"run exit status: 0 done, 1 error, 2 usage, 3 busy (lock held or foreign\n"
		"load, nothing run), 4 refused (settings, kit, suite or resume conditions),\n"
		"5 interrupted (DONE = ABORTED)\n");
}


void
HandleStopSignal(int)
{
	rb::Runner::RequestStop();
}


/** @brief Loads every manifest in @p directory; prints problems to stderr. */
bool
LoadSuites(const std::string& directory, std::vector<rb::SuiteSpec>* suites)
{
	bool ok = true;
	for (const std::string& name : rb::ListNames(directory)) {
		std::string text, error;
		rb::SettingsNode root;
		rb::SuiteSpec suite;
		if (!rb::ReadFile(directory + "/" + name, &text)
			|| !rb::ParseDriverSettingsTree(text, &root)
			|| !rb::SuiteFromTree(root, &suite, &error)) {
			fprintf(stderr, "renkubench: suite manifest %s/%s: %s\n", directory.c_str(),
				name.c_str(), error.empty() ? "cannot be read" : error.c_str());
			ok = false;
			continue;
		}
		suites->push_back(suite);
	}
	return ok;
}


int
Run(int argc, char** argv)
{
	rb::RunRequest request;
	for (int i = 2; i < argc; i++) {
		std::string arg = argv[i];
		bool hasValue = i + 1 < argc;
		if (arg == "--suites" && hasValue) {
			std::string list = argv[++i];
			std::replace(list.begin(), list.end(), ',', ' ');
			std::istringstream names(list);
			std::string name;
			while (names >> name)
				request.suites.push_back(name);
		} else if (arg == "--tier" && hasValue)
			request.tier = argv[++i];
		else if (arg == "--label" && hasValue)
			request.label = argv[++i];
		else if (arg == "--resume" && hasValue)
			request.resumeId = argv[++i];
		else if (arg == "--quiet")
			request.quiet = true;
		else {
			PrintUsage(stderr);
			return rb::kExitUsage;
		}
	}
	bool newRun = !request.suites.empty() && !request.tier.empty() && !request.label.empty();
	if (request.resumeId.empty() != newRun) {
		PrintUsage(stderr);
		return rb::kExitUsage;
	}

	std::string appDir = rb::ApplicationDirectory();
	rb::HaikuPlatform platform;
	rb::RunContext context;
	context.platform = &platform;
	context.settings = rb::LoadSettings();
	if (context.settings.status == rb::Settings::FileStatus::kUnreadable) {
		fprintf(stderr, "renkubench: settings file %s cannot be parsed\n",
			context.settings.path.c_str());
		return rb::kExitRefused;
	}
	context.kitDir = appDir + "/kit";
	context.appVersion = RB_VERSION;
	if (!LoadSuites(appDir + "/suites", &context.suites))
		return rb::kExitRefused;
	// Detection runs child processes (listdev, screenmode): before any timed step.
	rb::DetectMachine(context.settings, &context.facts);

	// Stop cleanly on INT/TERM/HUP, except where the signal is ignored (nohup).
	for (int signalNumber : {SIGINT, SIGTERM, SIGHUP}) {
		struct sigaction current;
		if (sigaction(signalNumber, nullptr, &current) == 0 && current.sa_handler == SIG_IGN)
			continue;
		struct sigaction action;
		memset(&action, 0, sizeof(action));
		action.sa_handler = HandleStopSignal;
		sigaction(signalNumber, &action, nullptr);
	}
	return rb::ExecuteRun(request, context);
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
	if (argc >= 2 && strcmp(argv[1], "run") == 0)
		return Run(argc, argv);
	PrintUsage(stderr);
	return 2;
}
