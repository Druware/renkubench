/**
 * @file test_stage6.cpp
 * @brief Unit tests of the browser suite (SPEC §5.4.6): scoring against real
 *        perf780 harness output, raw-file sections, the browser fingerprint,
 *        and rb_httpd over real loopback sockets. The whole-run test of browser
 *        steps (rb_httpd and wklrun stand-ins, memory samples) is in
 *        test_stage2.cpp.
 */
#include "Browser.h"
#include "FileUtil.h"
#include "Parsers.h"

#include "TestCheck.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

std::string
TempDir()
{
	char path[] = "/tmp/rb_stage6_XXXXXX";
	char* made = mkdtemp(path);
	return made != nullptr ? made : "";
}


/** @brief Value of @p metric in @p rows, NAN if absent. */
double
Value(const std::vector<rb::Measurement>& rows, const std::string& metric)
{
	for (const rb::Measurement& row : rows) {
		if (row.metric == metric)
			return row.value;
	}
	return NAN;
}


bool
Near(double a, double b, double relative = 1e-12)
{
	return std::fabs(a - b) <= relative * std::fabs(b);
}


void
TestSpeedometer(const std::string& fixtures)
{
	std::string text;
	CHECK(rb::ReadFile(fixtures + "/browser/speedometer-perf780.txt", &text));
	std::vector<rb::Measurement> rows = rb::Parse("speedometer", text);
	// score.py on the same sm.log: "score 7.864 +-0.647 iters[149 141 ... 242]".
	CHECK(Near(Value(rows, "score"), 7.8639645128146682));
	CHECK(Near(Value(rows, "score_delta"), 0.64680513992812261));
	CHECK(Near(Value(rows, "iter_0_total_ms"), 148.7) && Near(Value(rows, "iter_9_total_ms"), 241.8));
	CHECK(std::isnan(Value(rows, "iter_10_total_ms")));
	CHECK(Near(Value(rows, "committed_mb"), 250) && Near(Value(rows, "peak_committed_mb"), 300));
	int iterations = 0;
	for (const rb::Measurement& row : rows) {
		if (row.metric.compare(0, 5, "iter_") == 0) {
			iterations++;
			CHECK(row.unit == "ms" && row.better == "lower");
		}
	}
	CHECK(iterations == 10);
	CHECK(rows.size() == 14 && rows[0].metric == "score" && rows[0].better == "higher");

	// A page kit file missing (rb_httpd 404) fails the bench, whatever else came back.
	size_t log = text.find("==== log\n");
	std::string missing = text;
	missing.insert(log + 9, "12.0 MISSING /Speedometer3.1/resources/x.js\n");
	CHECK(rb::Parse("speedometer", missing).empty());
	// The favicon is exempt.
	std::string favicon = text;
	favicon.insert(log + 9, "12.0 NOFAVICON\n");
	CHECK(Near(Value(rb::Parse("speedometer", favicon), "score"), 7.8639645128146682));
	// A lost chunk (the first, with the string's opening quote): the JSON does not parse,
	// no data (score.py: BADJSON). Not every lost chunk breaks the JSON: one holding whole
	// array entries leaves it valid, for score.py too.
	size_t chunk = text.find("RESULTJSON[0] ");
	std::string lost = text;
	lost.erase(chunk, text.find('\n', chunk) - chunk);
	CHECK(rb::Parse("speedometer", lost).empty());
	// No memory section, no memory rows.
	std::string noMemory = text.substr(0, text.find("==== memory"));
	CHECK(rb::Parse("speedometer", noMemory).size() == 12);
	// samples=0 (a run shorter than the sampling interval): no memory rows either.
	std::string unsampled = noMemory + "==== memory\nsamples=0 last_bytes=-1 peak_bytes=-1\n";
	CHECK(rb::Parse("speedometer", unsampled).size() == 12);
	CHECK(rb::Parse("speedometer", "wklrun timeout 900 s\n==== log\n1.0 HEARTBEAT\n").empty());
}


void
TestJetStream(const std::string& fixtures)
{
	std::string text;
	CHECK(rb::ReadFile(fixtures + "/browser/jetstream-perf780.txt", &text));
	std::vector<rb::Measurement> rows = rb::Parse("jetstream", text);
	// jsscore.py on the same report.json: "jetstream score 133.932 n=59 ... Air=349.93".
	CHECK(Near(Value(rows, "score"), 133.93232263706616, 1e-12));
	CHECK(Value(rows, "tests") == 59);
	CHECK(Near(Value(rows, "Air_score"), 349.92899940417522));
	CHECK(rows.size() == 61);
	// The report section is what counts; without it there is no score.
	std::string noReport = text.substr(0, text.find("==== report"));
	CHECK(rb::Parse("jetstream", noReport).empty());
	// A test without a positive score: jsscore.py's log() would fail; no data.
	std::string broken = text;
	size_t current = broken.find("\"current\":[") + 11;
	broken.insert(current, "0,");	// the first test's score becomes 0
	CHECK(rb::Parse("jetstream", broken).empty());
}


void
TestScrollAndPageload()
{
	// perf780's scroll-base-off-1: "GET /done?frames=1629&ms=25004&worst=56".
	std::string scroll = "wklrun done scroll elapsed_ms=29000\n==== log\n"
		"3051.2 NOFAVICON\n29012.7 DONE frames=1629&ms=25004&worst=56\n"
		"==== memory\nsamples=2 last_bytes=104857600 peak_bytes=110100480\n";
	std::vector<rb::Measurement> rows = rb::Parse("scroll", scroll);
	CHECK(Value(rows, "frames") == 1629 && Value(rows, "worst_frame_ms") == 56
		&& Value(rows, "duration_ms") == 25004 && Value(rows, "committed_mb") == 100);
	CHECK(rows.size() == 5 && rows[0].better == "higher" && rows[1].better == "lower");
	CHECK(rb::Parse("scroll", "==== log\n1.0 DONE frames=x&ms=1&worst=2\n").empty());
	CHECK(rb::Parse("scroll", "==== log\n1.0 DONE frames=10&ms=1\n").empty());

	std::string pageload = "==== log\n"
		"9000.1 PAGELOAD jetstream_in_depth 0 120.5\n9000.2 PAGELOAD jetstream_in_depth 1 40.0\n"
		"9000.3 PAGELOAD jetstream_in_depth 2 44.0\n9000.4 PAGELOAD jetstream_in_depth 3 42.0\n"
		"9000.5 PAGELOAD speedometer_about 0 80.0\n9000.6 PAGELOAD speedometer_about 1 30.0\n"
		"9000.7 PAGELOAD speedometer_about 2 34.0\n9000.8 PAGELOAD-END 7\n";
	rows = rb::Parse("pageload", pageload);
	CHECK(Value(rows, "jetstream_in_depth_ms") == 42.0
		&& Value(rows, "jetstream_in_depth_first_ms") == 120.5);
	CHECK(Value(rows, "speedometer_about_ms") == 32.0 && Value(rows, "speedometer_about_first_ms") == 80);
	CHECK(rows.size() == 4);
	// Incomplete (END missing or announcing another count): no data.
	CHECK(rb::Parse("pageload", pageload.substr(0, pageload.find("9000.8"))).empty());
	std::string wrongCount = pageload;
	wrongCount.replace(wrongCount.find("END 7"), 5, "END 9");
	CHECK(rb::Parse("pageload", wrongCount).empty());
	// One load per page: that load is the value.
	rows = rb::Parse("pageload", "==== log\n1 PAGELOAD a 0 50.0\n2 PAGELOAD-END 1\n");
	CHECK(Value(rows, "a_ms") == 50 && Value(rows, "a_first_ms") == 50);
}


void
TestSectionsAndFingerprint()
{
	auto sections = rb::BrowserSections("out 1\nout 2\n==== log\na\nb\n==== report\n{}\n==== x");
	CHECK(sections[""] == "out 1\nout 2\n" && sections["log"] == "a\nb\n"
		&& sections["report"] == "{}\n" && sections.count("x") == 1 && sections["x"].empty());
	CHECK(rb::BrowserSectionHeader("log") == "==== log\n");

	std::vector<std::string> bad;
	std::vector<std::string> env = rb::JscEnvironment("JSC_useDFGJIT=0 JSC_useJIT=false", &bad);
	CHECK(env.size() == 2 && bad.empty());
	rb::JscEnvironment("LD_PRELOAD=x JSC_=1 JSC_x= JSC_ok=1", &bad);
	CHECK(bad.size() == 3);
	std::string a = rb::BrowserFingerprint("x86_64", {"JSC_useJIT=false", "JSC_useDFGJIT=0"});
	CHECK(a == "engine=webkitlegacy jit=jit jsc_env=JSC_useDFGJIT=0 JSC_useJIT=false "
		"served_from=rb_httpd-loopback");
	CHECK(a == rb::BrowserFingerprint("x86_64", {"JSC_useDFGJIT=0", "JSC_useJIT=false"}));
	CHECK(rb::BrowserFingerprint("arm64", {}) == "engine=webkitlegacy jit=cloop jsc_env=- "
		"served_from=rb_httpd-loopback");
	CHECK(rb::BrowserFingerprint("x86_64", {}) != rb::BrowserFingerprint("arm64", {}));
}


// ---- rb_httpd over loopback (needs the host-built binary: RB_HTTPD) ----

int
Connect(int port)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in address;
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_port = htons(static_cast<uint16_t>(port));
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(fd, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) != 0) {
		close(fd);
		return -1;
	}
	struct timeval timeout = {5, 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
	return fd;
}


void
Send(int fd, const std::string& text)
{
	size_t sent = 0;
	while (sent < text.size()) {
		ssize_t n = send(fd, text.data() + sent, text.size() - sent, 0);
		if (n <= 0)
			return;
		sent += n;
	}
}


/** @brief Reads one response (headers + Content-Length body); "" on EOF or timeout. */
std::string
ReadResponse(int fd, std::string* pending, bool head = false)
{
	for (;;) {
		size_t end = pending->find("\r\n\r\n");
		if (end != std::string::npos) {
			size_t length = 0;
			size_t at = pending->find("Content-Length: ");
			if (at != std::string::npos && at < end)
				length = strtoul(pending->c_str() + at + 16, nullptr, 10);
			size_t total = end + 4 + (head ? 0 : length);
			if (pending->size() >= total) {
				std::string response = pending->substr(0, total);
				pending->erase(0, total);
				return response;
			}
		}
		char buffer[65536];
		ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
		if (n <= 0)
			return "";
		pending->append(buffer, n);
	}
}


/** @brief One request on a fresh connection; the response. */
std::string
Request(int port, const std::string& request)
{
	int fd = Connect(port);
	if (fd < 0)
		return "";
	Send(fd, request);
	std::string pending;
	std::string response = ReadResponse(fd, &pending);
	close(fd);
	return response;
}


void
TestHttpd()
{
	const char* binary = getenv("RB_HTTPD");
	if (binary == nullptr || access(binary, X_OK) != 0) {
		fprintf(stderr, "  note: RB_HTTPD not set to an rb_httpd binary; rb_httpd tests skipped\n");
		return;
	}
	std::string dir = TempDir();
	std::string root = dir + "/pages";
	rb::MakeDirectories(root + "/Suite");
	rb::WriteFile(root + "/Suite/index.html", "<html><head><title>t</title></head>body</html>");
	rb::WriteFile(root + "/Suite/other.html", "<html><head></head>other</html>");
	rb::WriteFile(root + "/Suite/app.mjs", "export const x = 1;\n");
	rb::WriteFile(dir + "/shim.js", "window.__shim=1;");
	std::string log = dir + "/log", report = dir + "/report", out = dir + "/out";

	pid_t child = fork();
	if (child == 0) {
		int fd = open(out.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
		dup2(fd, STDOUT_FILENO);
		dup2(fd, STDERR_FILENO);
		execl(binary, binary, "--root", root.c_str(), "--log", log.c_str(), "--report",
			report.c_str(), "--shim", (dir + "/shim.js").c_str(), "--port", "0", (char*)nullptr);
		_exit(127);
	}
	int port = -1;
	for (int i = 0; i < 250 && port < 0; i++) {
		std::string text;
		rb::ReadFile(out, &text);
		size_t at = text.find("listening 127.0.0.1:");
		if (at != std::string::npos && text.find('\n', at) != std::string::npos)
			port = atoi(text.c_str() + at + 20);
		else
			usleep(20000);
	}
	CHECK(port > 0);
	if (port <= 0) {
		kill(child, SIGKILL);
		waitpid(child, nullptr, 0);
		rb::RemoveTree(dir);
		return;
	}

	// Keep-alive: two requests on one connection, then a pipelined pair in one write.
	int fd = Connect(port);
	std::string pending;
	Send(fd, "GET /Suite/ HTTP/1.1\r\nHost: x\r\n\r\n");
	std::string first = ReadResponse(fd, &pending);
	CHECK(first.find("HTTP/1.1 200 OK") == 0 && first.find("Connection: keep-alive") != std::string::npos);
	CHECK(first.find("Content-Type: text/html") != std::string::npos);
	CHECK(first.find("<head><script>window.__shim=1;</script><title>") != std::string::npos);
	Send(fd, "GET /Suite/app.mjs?x=1 HTTP/1.1\r\nHost: x\r\n\r\n");
	std::string second = ReadResponse(fd, &pending);
	CHECK(second.find("200 OK") != std::string::npos
		&& second.find("Content-Type: text/javascript") != std::string::npos
		&& second.find("export const x = 1;") != std::string::npos);
	Send(fd, "GET /Suite/other.html HTTP/1.1\r\n\r\nHEAD /Suite/app.mjs HTTP/1.1\r\n\r\n");
	std::string third = ReadResponse(fd, &pending);
	std::string fourth = ReadResponse(fd, &pending, true);
	CHECK(third.find("other</html>") != std::string::npos
		&& third.find("__shim") == std::string::npos);	// only index.html gets the shim
	CHECK(fourth.find("200 OK") != std::string::npos && fourth.find("export") == std::string::npos
		&& fourth.find("Content-Length: 20") != std::string::npos);
	close(fd);

	// Log, done, report, missing files, favicon, path escapes, Connection: close.
	CHECK(Request(port, "GET /__log?m=0.1%20top%20RESULTJSON%5B0%5D+%22a%22&r=0.5 HTTP/1.1\r\n\r\n")
		.find("200 OK") != std::string::npos);
	CHECK(Request(port, "GET /done?frames=1629&ms=25004&worst=56 HTTP/1.1\r\n\r\n")
		.find("200 OK") != std::string::npos);
	std::string body = "{\"JetStream2.0\":{}}";
	CHECK(Request(port, "POST /report HTTP/1.1\r\nContent-Length: " + std::to_string(body.size())
		+ "\r\n\r\n" + body).find("200 OK") != std::string::npos);
	CHECK(Request(port, "GET /Suite/nope.js HTTP/1.1\r\n\r\n").find("404") != std::string::npos);
	CHECK(Request(port, "GET /favicon.ico HTTP/1.1\r\n\r\n").find("404") != std::string::npos);
	CHECK(Request(port, "GET /Suite/../../etc/passwd HTTP/1.1\r\n\r\n").find("400") != std::string::npos);
	CHECK(Request(port, "DELETE /Suite/ HTTP/1.1\r\n\r\n").find("405") != std::string::npos);
	fd = Connect(port);
	pending.clear();
	Send(fd, "GET /Suite/app.mjs HTTP/1.1\r\nConnection: close\r\n\r\n");
	CHECK(ReadResponse(fd, &pending).find("Connection: close") != std::string::npos);
	char byte;
	CHECK(recv(fd, &byte, 1, 0) == 0);	// the server closed it
	close(fd);

	// Backlog >= 64: 80 connections opened at once are all served.
	std::vector<int> many;
	for (int i = 0; i < 80; i++)
		many.push_back(Connect(port));
	int served = 0;
	for (int connection : many) {
		if (connection < 0)
			continue;
		Send(connection, "GET /Suite/app.mjs HTTP/1.1\r\n\r\n");
		std::string buffer;
		served += ReadResponse(connection, &buffer).find("200 OK") != std::string::npos;
		close(connection);
	}
	CHECK(served == 80);

	kill(child, SIGTERM);
	int status = 0;
	waitpid(child, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	std::string text;
	rb::ReadFile(log, &text);
	CHECK(text.find(" 0.1 top RESULTJSON[0] \"a\"\n") != std::string::npos);
	CHECK(text.find(" DONE frames=1629&ms=25004&worst=56\n") != std::string::npos);
	CHECK(text.find(" REPORT 19 bytes\n") != std::string::npos);
	CHECK(text.find(" MISSING /Suite/nope.js\n") != std::string::npos);
	CHECK(text.find(" MISSING /favicon.ico") == std::string::npos
		&& text.find(" NOFAVICON\n") != std::string::npos);
	CHECK(rb::ReadFile(report, &text) && text == body);
	rb::ReadFile(out, &text);
	CHECK(text.find("rb_httpd served ") != std::string::npos
		&& text.find(", 1 missing") != std::string::npos);	// nope.js; ".." is a 400, not a miss
	rb::RemoveTree(dir);
}

}	// namespace


void
RunStage6Tests(const std::string& fixtures)
{
	TestSpeedometer(fixtures);
	TestJetStream(fixtures);
	TestScrollAndPageload();
	TestSectionsAndFingerprint();
	TestHttpd();
}
