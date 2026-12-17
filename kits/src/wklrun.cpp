/*
 * Copyright 2026, Druware. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

/**
 * @file wklrun.cpp
 * @brief Browser runner of the browser suite (SPEC §5.4.6): one WebKitLegacy
 *        BWebView in a fixed window, one URL, exit on the page's completion signal.
 *
 * Usage: wklrun --settings <dir> [--timeout <s>] <url>
 *
 * Opens a window with the frame perf780 forced (BRect(40, 40, 1440, 1140), about
 * 1400 x 1100), loads @p url and waits until the page sets its title to
 * "RB-DONE <what>" (the result shim, scroll.html and pageload.html do). Browser
 * state lives only in the private settings directory (persistent storage path,
 * created by the engine under the run's tmp/), so nothing carries over between
 * runs: no session, no cookies, no cache on disk from earlier runs.
 *
 * Output (stdout, one line per event): "wklrun start", "wklrun load-finished",
 * "wklrun title", "wklrun done <what> elapsed_ms=<n>", "wklrun timeout", "wklrun
 * load-failed". Exit status: 0 done, 2 the main document failed to load, 3
 * timeout, 4 the page reported a failure ("RB-DONE <what>-fail"). The process
 * leaves with _exit() right after the completion line, without tearing WebKit
 * down, so the engine's timed window ends at the completion signal.
 */
#include <Application.h>
#include <GroupLayout.h>
#include <MessageRunner.h>
#include <OS.h>
#include <String.h>

#include <WebPage.h>
#include <WebSettings.h>
#include <WebView.h>
#include <WebWindow.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>


namespace {

const uint32 kMsgTimeout = 'wkto';
bigtime_t sStart = 0;


/** @brief Prints one event line with the time since start and flushes. */
void
Event(const char* what, const char* detail = "")
{
	printf("wklrun %s%s%s t_ms=%lld\n", what, detail[0] != '\0' ? " " : "", detail,
		static_cast<long long>((system_time() - sStart) / 1000));
	fflush(stdout);
}


/** @brief Prints @p what and leaves immediately with @p status (see the file comment). */
void
Finish(const char* what, const char* detail, int status)
{
	Event(what, detail);
	_exit(status);
}


/** @brief The browser window: one BWebView, completion and failure hooks. */
class RunWindow : public BWebWindow {
public:
	RunWindow(const char* url)
		:
		BWebWindow(BRect(40, 40, 1440, 1140), "wklrun", B_TITLED_WINDOW_LOOK,
			B_NORMAL_WINDOW_FEEL, B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_ASYNCHRONOUS_CONTROLS
				| B_AUTO_UPDATE_SIZE_LIMITS),
		fURL(url)
	{
		SetLayout(new BGroupLayout(B_VERTICAL));
		fView = new BWebView("wklrun");
		AddChild(fView);
		SetCurrentWebView(fView);
	}

	void Start()
	{
		Show();
		if (LockLooper()) {
			fView->LoadURL(fURL.String());
			UnlockLooper();
		}
		Event("start", fURL.String());
	}

	void TitleChanged(const BString& title, BWebView* view) override
	{
		if (title.StartsWith("RB-DONE ")) {
			BString what = title.String() + strlen("RB-DONE ");
			BString detail = what;
			detail << " elapsed_ms=" << (system_time() - sStart) / 1000;
			Finish("done", detail.String(), what.EndsWith("-fail") ? 4 : 0);
		}
		Event("title", title.String());
		BWebWindow::TitleChanged(title, view);
	}

	void LoadFinished(const BString& url, BWebView* view) override
	{
		Event("load-finished", url.String());
		BWebWindow::LoadFinished(url, view);
	}

	void LoadFailed(const BString& url, BWebView* view) override
	{
		if (url == fURL)
			Finish("load-failed", url.String(), 2);
		Event("load-failed-subframe", url.String());
		BWebWindow::LoadFailed(url, view);
	}

	void MainDocumentError(const BString& failingURL, const BString& description,
		BWebView* view) override
	{
		BString detail = failingURL;
		detail << " (" << description << ")";
		Finish("load-failed", detail.String(), 2);
		(void)view;
	}

	// Pages must not open windows or close this one; log it and carry on.
	void NewWindowRequested(const BString& url, bool primaryAction) override
	{
		Event("new-window-ignored", url.String());
		(void)primaryAction;
	}

	void CloseWindowRequested(BWebView* view) override
	{
		Event("close-window-ignored");
		(void)view;
	}

	bool QuitRequested() override
	{
		return true;
	}

private:
	BString fURL;
	BWebView* fView;
};


/** @brief The application: WebKit setup, the window and the timeout. */
class RunApp : public BApplication {
public:
	RunApp(const char* url, const char* settingsDir, int timeoutS)
		:
		BApplication("application/x-vnd.Druware-RenkuBench-wklrun"),
		fURL(url),
		fSettingsDir(settingsDir),
		fTimeoutS(timeoutS)
	{
	}

	void ReadyToRun() override
	{
		BWebPage::InitializeOnce();
		BWebPage::SetCacheModel(B_WEBKIT_CACHE_MODEL_WEB_BROWSER);
		BWebSettings::SetPersistentStoragePath(fSettingsDir);
		BMessage timeout(kMsgTimeout);
		fTimeout = new BMessageRunner(be_app_messenger, &timeout,
			static_cast<bigtime_t>(fTimeoutS) * 1000000, 1);
		RunWindow* window = new RunWindow(fURL);
		window->Start();
	}

	void MessageReceived(BMessage* message) override
	{
		if (message->what == kMsgTimeout) {
			BString detail;
			detail << fTimeoutS << " s";
			Finish("timeout", detail.String(), 3);
		}
		BApplication::MessageReceived(message);
	}

private:
	const char* fURL;
	BString fSettingsDir;
	int fTimeoutS;
	BMessageRunner* fTimeout = nullptr;
};


int
Usage()
{
	fprintf(stderr, "usage: wklrun --settings <dir> [--timeout <s>] <url>\n");
	return 1;
}

}	// namespace


int
main(int argc, char** argv)
{
	sStart = system_time();
	const char* settingsDir = nullptr;
	const char* url = nullptr;
	int timeoutS = 600;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--settings") == 0 && i + 1 < argc)
			settingsDir = argv[++i];
		else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc)
			timeoutS = atoi(argv[++i]);
		else if (argv[i][0] != '-' && url == nullptr)
			url = argv[i];
		else
			return Usage();
	}
	if (settingsDir == nullptr || url == nullptr || timeoutS <= 0)
		return Usage();
	RunApp app(url, settingsDir, timeoutS);
	app.Run();
	return 0;
}
