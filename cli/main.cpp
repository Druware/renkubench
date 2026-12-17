/**
 * @file main.cpp
 * @brief renkubench command line front end (SPEC §2.2).
 *
 * Commands: `--version`, `detect`, `run`, `compare`, `report`, `calibrate`.
 * No BApplication, no window.
 */
#include "Boot.h"
#include "Commands.h"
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
#include <cstdlib>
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
		"  run --suites <s1,s2,...> --tier <smoke|quick|full|browser> --label <label>\n"
		"      [--campaign <name> --side <A|B>] [--quiet]\n"
		"              run benchmark suites; results in <run_root>/runs/<runid>/\n"
		"  run --suites ... --tier ... --label ... --campaign <name> --overlay-dir <dir>\n"
		"      [--order ABBAAB] [--quiet]\n"
		"              overlay A/B in one session: side B's children load the libraries\n"
		"              in <dir> through LIBRARY_PATH; one run per block\n"
		"      [--expect <file,...>] [--calibration] [--order ABBAAB]\n"
		"  run --resume <runid> [--quiet]\n"
		"              continue an interrupted run (same boot only)\n"
		"  compare [--md] [--timekeeping] [--calib-dir D] [--legacy-machine N]\n"
		"      [--legacy-env E] <run>... [--vs <run>...]\n"
		"              compare runs (side A, then side B after --vs); one run: summary\n"
		"  report <campaign> [--md] [--timekeeping] [--calib-dir D]\n"
		"              compare a campaign's sides; writes report.md and compare.txt\n"
		"  calibrate [--calib-dir D] [--legacy-machine N] [--legacy-env E] <x1> <y1> ...\n"
		"  calibrate --campaign <name>\n"
		"              A/A calibration from pairs of runs of the same system\n"
		"  campaign [<name> [--next | --create --tier T --suites S [--mode M] [--order O]\n"
		"      [--expect F] [--calibration]]]\n"
		"              list, show or create campaigns; --next: what to run next\n"
		"  history [--metric <glob>] [--machine <name>]\n"
		"              medians over time (history.jsonl)\n"
		"  import-legacy [--legacy-machine N] [--legacy-env E] <dir>...\n"
		"              add shell-harness runs to history.jsonl (read-only)\n"
		"  boot-stamp [--install | --remove]\n"
		"              boot stamp line in UserBootscript (boot suite)\n"
		"  --version   print the version\n"
		"\n"
		"run exit status: 0 done, 1 error, 2 usage, 3 busy (lock held or foreign\n"
		"load, nothing run), 4 refused (settings, kit, suite or resume conditions),\n"
		"5 interrupted (DONE = ABORTED). compare, report, calibrate: 0 ok, 1 error,\n"
		"2 usage\n");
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


/**
 * @brief `boot-stamp [--install | --remove]` (SPEC §5.4.5): manages renkubench's one
 *        marked line in ~/config/settings/boot/UserBootscript; without an option,
 *        shows the current state.
 */
int
BootStamp(int argc, char** argv)
{
	std::string option = argc > 2 ? argv[2] : "";
	if (argc > 3 || (!option.empty() && option != "--install" && option != "--remove")) {
		PrintUsage(stderr);
		return 2;
	}
	std::string settingsDir = rb::UserSettingsDirectory();
	if (settingsDir.empty()) {
		fprintf(stderr, "renkubench: no user settings directory\n");
		return 1;
	}
	std::string script = settingsDir + "/boot/UserBootscript";
	std::string runRoot = rb::LoadSettings().Get("run_root");
	std::string kitDir = rb::ApplicationDirectory() + "/kit";
	std::string message;
	if (option == "--install") {
		if (!rb::IsExecutableFile(kitDir + "/rb_stamp")) {
			fprintf(stderr, "renkubench: %s/rb_stamp is missing\n", kitDir.c_str());
			return 1;
		}
		if (!rb::MakeDirectories(runRoot + "/boot")) {
			fprintf(stderr, "renkubench: cannot create %s/boot\n", runRoot.c_str());
			return 1;
		}
		bool ok = rb::InstallStampLine(script, rb::StampLine(kitDir, rb::StampPath(runRoot)),
			&message);
		printf("%s\n", message.c_str());
		return ok ? 0 : 1;
	}
	if (option == "--remove") {
		bool ok = rb::RemoveStampLine(script, &message);
		printf("%s\n", message.c_str());
		return ok ? 0 : 1;
	}
	std::vector<std::string> lines = rb::StampLines(script);
	printf("%s: %zu boot stamp line(s)\n", script.c_str(), lines.size());
	for (const std::string& line : lines)
		printf("  %s\n", line.c_str());
	std::string stamp;
	printf("stamp file %s: %s\n", rb::StampPath(runRoot).c_str(),
		rb::ReadFile(rb::StampPath(runRoot), &stamp) ? stamp.c_str() : "none\n");
	return 0;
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
		else if (arg == "--campaign" && hasValue)
			request.campaign = argv[++i];
		else if (arg == "--side" && hasValue)
			request.side = argv[++i];
		else if (arg == "--overlay-dir" && hasValue)
			request.overlayDir = argv[++i];
		else if (arg == "--order" && hasValue)
			request.order = argv[++i];
		else if (arg == "--expect" && hasValue) {
			std::string list = argv[++i];
			std::replace(list.begin(), list.end(), ',', ' ');
			std::istringstream names(list);
			std::string name;
			while (names >> name)
				request.expect.push_back(name);
		} else if (arg == "--calibration")
			request.calibration = true;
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
	context.parseSettings = rb::ParseDriverSettingsTree;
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
	if (!request.overlayDir.empty() && request.side.empty())
		return rb::ExecuteOverlayCampaign(request, context);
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
	if (argc >= 2 && strcmp(argv[1], "boot-stamp") == 0)
		return BootStamp(argc, argv);
	const char* commands[] = {"compare", "report", "calibrate", "campaign", "history",
		"import-legacy"};
	for (const char* command : commands) {
		if (argc < 2 || strcmp(argv[1], command) != 0)
			continue;
		rb::Settings settings = rb::LoadSettings();
		rb::CommandContext context;
		context.runRoot = settings.Get("run_root");
		context.parseSettings = rb::ParseDriverSettingsTree;
		context.sentinelDriftMax = atof(settings.Get("limits.sentinel_drift_max").c_str());
		if (!LoadSuites(rb::ApplicationDirectory() + "/suites", &context.suites))
			return 1;
		std::vector<std::string> args(argv + 2, argv + argc);
		if (strcmp(command, "compare") == 0)
			return rb::CompareCommand(args, context);
		if (strcmp(command, "report") == 0)
			return rb::ReportCommand(args, context);
		if (strcmp(command, "calibrate") == 0)
			return rb::CalibrateCommand(args, context);
		if (strcmp(command, "campaign") == 0)
			return rb::CampaignCommand(args, context);
		if (strcmp(command, "history") == 0)
			return rb::HistoryCommand(args, context);
		return rb::ImportLegacyCommand(args, context);
	}
	PrintUsage(stderr);
	return 2;
}
