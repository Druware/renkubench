/*
 * Copyright 2026, Druware. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

/**
 * @file rb_httpd.c
 * @brief Loopback HTTP server for the browser suite (SPEC §2.3, §5.4.6).
 *
 * Usage: rb_httpd --root <page kit> --log <file> --report <file> [--shim <file>] [--port <n>]
 *
 * Serves the page kit's static files on 127.0.0.1 (port 0 = any free port) with
 * HTTP/1.1 keep-alive, one thread, poll(), listen backlog 128. Prints
 * "rb_httpd listening 127.0.0.1:<port>" once it accepts connections, and
 * "rb_httpd served <n> request(s), <m> missing" when stopped by SIGTERM/SIGINT.
 *
 *   GET /__log?m=<text>   appends "<ms since start> <text>" to the log file (the
 *                         result shim's channel, replacing srv.py's /__log)
 *   GET /done?<query>     appends "DONE <query>" (scroll.html's report)
 *   POST /report          writes the body to the report file and appends
 *                         "REPORT <n> bytes" (JetStream with ?report=true)
 *   GET <path>            the file under the root ("/" -> index.html; the query is
 *                         ignored). Every index.html gets the shim inserted after
 *                         its first "<head>", as srv.py did. A missing file is a 404
 *                         and a "MISSING <path>" log line, which fails the bench
 *                         (no live fetches); /favicon.ico is exempt ("NOFAVICON").
 *
 * No caching headers are sent, as srv.py sent none. Plain C, POSIX + BSD sockets.
 */
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_CONNECTIONS 256
#define MAX_HEADER (64 * 1024)
#define MAX_BODY (64 * 1024 * 1024)
#define BACKLOG 128

/** @brief One client connection: input buffer and the pending response. */
typedef struct {
	int fd;
	char* in;			/* received bytes not yet consumed */
	size_t inLength, inSize;
	char* out;			/* response being sent */
	size_t outLength, outSent;
	int closeAfter;		/* close once the response is sent */
} Connection;

static const char* sRoot;
static const char* sLogPath;
static const char* sReportPath;
static char* sShim;			/* "<script>...</script>" or NULL */
static size_t sShimLength;
static volatile sig_atomic_t sStop = 0;
static long sRequests = 0, sMissing = 0;
static struct timespec sStart;


static void
OnSignal(int sig)
{
	(void)sig;
	sStop = 1;
}


static double
ElapsedMs(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (now.tv_sec - sStart.tv_sec) * 1000.0 + (now.tv_nsec - sStart.tv_nsec) / 1e6;
}


/** @brief Appends one line "<ms> <text>\n" to the log file (one write(), O_APPEND). */
static void
LogLine(const char* format, ...)
{
	char line[4096];
	int length = snprintf(line, sizeof(line), "%.1f ", ElapsedMs());
	va_list args;
	va_start(args, format);
	length += vsnprintf(line + length, sizeof(line) - length - 1, format, args);
	va_end(args);
	if (length > (int)sizeof(line) - 2)
		length = sizeof(line) - 2;
	line[length++] = '\n';
	int fd = open(sLogPath, O_WRONLY | O_CREAT | O_APPEND, 0644);
	if (fd < 0)
		return;
	ssize_t ignored = write(fd, line, length);
	(void)ignored;
	close(fd);
}


static int
HexValue(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}


/** @brief Percent-decodes @p in (length @p length) into a new string; '+' -> ' ' if @p plus. */
static char*
Decode(const char* in, size_t length, int plus)
{
	char* out = malloc(length + 1);
	size_t j = 0;
	for (size_t i = 0; i < length; i++) {
		if (in[i] == '%' && i + 2 < length && HexValue(in[i + 1]) >= 0
				&& HexValue(in[i + 2]) >= 0) {
			out[j++] = (char)(HexValue(in[i + 1]) * 16 + HexValue(in[i + 2]));
			i += 2;
		} else if (in[i] == '+' && plus)
			out[j++] = ' ';
		else
			out[j++] = in[i];
	}
	out[j] = '\0';
	return out;
}


static const char*
ContentType(const char* path)
{
	static const struct { const char* suffix; const char* type; } kTypes[] = {
		{".html", "text/html"}, {".htm", "text/html"}, {".js", "text/javascript"},
		{".mjs", "text/javascript"}, {".css", "text/css"}, {".json", "application/json"},
		{".map", "application/json"}, {".svg", "image/svg+xml"}, {".png", "image/png"},
		{".jpg", "image/jpeg"}, {".jpeg", "image/jpeg"}, {".gif", "image/gif"},
		{".webp", "image/webp"}, {".ico", "image/vnd.microsoft.icon"},
		{".woff", "font/woff"}, {".woff2", "font/woff2"}, {".ttf", "font/ttf"},
		{".wasm", "application/wasm"}, {".txt", "text/plain"}, {".md", "text/plain"},
		{".xml", "text/xml"},
	};
	size_t length = strlen(path);
	for (size_t i = 0; i < sizeof(kTypes) / sizeof(kTypes[0]); i++) {
		size_t suffix = strlen(kTypes[i].suffix);
		if (length >= suffix && strcasecmp(path + length - suffix, kTypes[i].suffix) == 0)
			return kTypes[i].type;
	}
	return "application/octet-stream";
}


/** @brief Queues a response: status line, headers, then @p body (taken over, may be NULL). */
static void
Respond(Connection* c, int status, const char* reason, const char* type, char* body,
	size_t bodyLength, int head)
{
	char header[512];
	int length = snprintf(header, sizeof(header),
		"HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: %s\r\n\r\n",
		status, reason, type, bodyLength, c->closeAfter ? "close" : "keep-alive");
	size_t total = length + (head ? 0 : bodyLength);
	c->out = malloc(total);
	memcpy(c->out, header, length);
	if (!head && bodyLength > 0)
		memcpy(c->out + length, body, bodyLength);
	free(body);
	c->outLength = total;
	c->outSent = 0;
}


/** @brief Reads a whole file; NULL if it is not a readable regular file. */
static char*
ReadWhole(const char* path, size_t* length)
{
	struct stat info;
	if (stat(path, &info) != 0 || !S_ISREG(info.st_mode))
		return NULL;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return NULL;
	char* data = malloc(info.st_size + 1);
	size_t done = 0;
	while (done < (size_t)info.st_size) {
		ssize_t n = read(fd, data + done, info.st_size - done);
		if (n <= 0)
			break;
		done += n;
	}
	close(fd);
	if (done != (size_t)info.st_size) {
		free(data);
		return NULL;
	}
	*length = done;
	return data;
}


/** @brief Inserts the shim after the first "<head>" of @p data (srv.py's rule). */
static char*
InsertShim(char* data, size_t* length)
{
	if (sShim == NULL)
		return data;
	const char* marker = "<head>";
	size_t markerLength = strlen(marker);
	for (size_t i = 0; i + markerLength <= *length; i++) {
		if (memcmp(data + i, marker, markerLength) != 0)
			continue;
		size_t at = i + markerLength;
		char* out = malloc(*length + sShimLength);
		memcpy(out, data, at);
		memcpy(out + at, sShim, sShimLength);
		memcpy(out + at + sShimLength, data + at, *length - at);
		*length += sShimLength;
		free(data);
		return out;
	}
	return data;
}


/** @brief Handles one complete request; queues the response on @p c. */
static void
Handle(Connection* c, const char* method, const char* target, const char* body,
	size_t bodyLength)
{
	sRequests++;
	int head = strcmp(method, "HEAD") == 0;
	const char* query = strchr(target, '?');
	size_t pathLength = query != NULL ? (size_t)(query - target) : strlen(target);
	char* path = Decode(target, pathLength, 0);

	if (strcmp(method, "POST") == 0) {
		if (strcmp(path, "/report") == 0) {
			int fd = open(sReportPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
			if (fd >= 0) {
				ssize_t ignored = write(fd, body, bodyLength);
				(void)ignored;
				close(fd);
			}
			LogLine("REPORT %zu bytes", bodyLength);
			Respond(c, 200, "OK", "text/plain", NULL, 0, 0);
		} else
			Respond(c, 404, "Not Found", "text/plain", NULL, 0, 0);
		free(path);
		return;
	}
	if (strcmp(method, "GET") != 0 && !head) {
		c->closeAfter = 1;
		Respond(c, 405, "Method Not Allowed", "text/plain", NULL, 0, 0);
		free(path);
		return;
	}
	if (strcmp(path, "/__log") == 0) {
		char* message = NULL;
		for (const char* p = query; p != NULL; p = strchr(p + 1, '&')) {
			if (strncmp(p + 1, "m=", 2) == 0) {
				const char* end = strchr(p + 3, '&');
				message = Decode(p + 3, end != NULL ? (size_t)(end - p - 3) : strlen(p + 3), 1);
				break;
			}
		}
		LogLine("%s", message != NULL ? message : "");
		free(message);
		Respond(c, 200, "OK", "text/plain", NULL, 0, head);
		free(path);
		return;
	}
	if (strcmp(path, "/done") == 0) {
		LogLine("DONE %s", query != NULL ? query + 1 : "");
		Respond(c, 200, "OK", "text/plain", NULL, 0, head);
		free(path);
		return;
	}
	if (path[0] != '/' || strstr(path, "/../") != NULL
		|| (strlen(path) >= 3 && strcmp(path + strlen(path) - 3, "/..") == 0)) {
		c->closeAfter = 1;
		Respond(c, 400, "Bad Request", "text/plain", NULL, 0, head);
		free(path);
		return;
	}
	size_t fileLength = strlen(sRoot) + strlen(path) + 16;
	char* file = malloc(fileLength);
	snprintf(file, fileLength, "%s%s%s", sRoot, path,
		path[strlen(path) - 1] == '/' ? "index.html" : "");
	size_t length = 0;
	char* data = ReadWhole(file, &length);
	if (data == NULL) {
		if (strcmp(path, "/favicon.ico") == 0)
			LogLine("NOFAVICON");
		else {
			sMissing++;
			LogLine("MISSING %s", path);
			fprintf(stderr, "rb_httpd: 404 %s\n", path);
		}
		Respond(c, 404, "Not Found", "text/plain", NULL, 0, head);
	} else {
		size_t nameLength = strlen(file);
		if (nameLength >= 11 && strcmp(file + nameLength - 11, "/index.html") == 0)
			data = InsertShim(data, &length);
		Respond(c, 200, "OK", ContentType(file), data, length, head);
	}
	free(file);
	free(path);
}


/** @brief Finds the value of header @p name in the header block @p headers (case-insensitive). */
static int
HeaderValue(const char* headers, const char* name, char* value, size_t size)
{
	size_t nameLength = strlen(name);
	for (const char* line = headers; line != NULL && *line != '\0';) {
		const char* end = strstr(line, "\r\n");
		if (end == NULL || end == line)
			break;
		if ((size_t)(end - line) > nameLength && strncasecmp(line, name, nameLength) == 0
				&& line[nameLength] == ':') {
			const char* v = line + nameLength + 1;
			while (*v == ' ' || *v == '\t')
				v++;
			size_t length = end - v;
			if (length >= size)
				length = size - 1;
			memcpy(value, v, length);
			value[length] = '\0';
			return 1;
		}
		line = end + 2;
	}
	return 0;
}


/**
 * @brief Parses and handles the first complete request in @p c's input, if any.
 * @return 1 if a response was queued, 0 if more input is needed, -1 to close.
 */
static int
ProcessInput(Connection* c)
{
	if (c->inLength == 0)
		return 0;
	char* end = NULL;
	for (size_t i = 0; i + 3 < c->inLength; i++) {
		if (memcmp(c->in + i, "\r\n\r\n", 4) == 0) {
			end = c->in + i;
			break;
		}
	}
	if (end == NULL)
		return c->inLength > MAX_HEADER ? -1 : 0;
	size_t headerLength = end - c->in + 4;
	char* header = malloc(headerLength + 1);
	memcpy(header, c->in, headerLength);
	header[headerLength] = '\0';

	char method[16], target[8192], version[16];
	if (sscanf(header, "%15s %8191s %15s", method, target, version) != 3) {
		free(header);
		return -1;
	}
	const char* headers = strstr(header, "\r\n") + 2;
	char value[64];
	size_t bodyLength = 0;
	if (HeaderValue(headers, "Content-Length", value, sizeof(value)))
		bodyLength = strtoul(value, NULL, 10);
	if (bodyLength > MAX_BODY) {
		free(header);
		return -1;
	}
	if (c->inLength < headerLength + bodyLength) {
		free(header);
		return 0;
	}
	int keepAlive = strcmp(version, "HTTP/1.1") == 0;
	if (HeaderValue(headers, "Connection", value, sizeof(value)))
		keepAlive = strcasecmp(value, "close") != 0
			&& (keepAlive || strcasecmp(value, "keep-alive") == 0);
	c->closeAfter = !keepAlive;
	Handle(c, method, target, c->in + headerLength, bodyLength);
	free(header);

	size_t used = headerLength + bodyLength;
	memmove(c->in, c->in + used, c->inLength - used);
	c->inLength -= used;
	return 1;
}


static void
CloseConnection(Connection* c)
{
	close(c->fd);
	free(c->in);
	free(c->out);
	memset(c, 0, sizeof(*c));
	c->fd = -1;
}


static int
Usage(void)
{
	fprintf(stderr, "usage: rb_httpd --root <dir> --log <file> --report <file> [--shim <file>]"
		" [--port <n>]\n");
	return 2;
}


int
main(int argc, char** argv)
{
	int port = 0;
	const char* shimPath = NULL;
	for (int i = 1; i + 1 < argc; i += 2) {
		if (strcmp(argv[i], "--root") == 0)
			sRoot = argv[i + 1];
		else if (strcmp(argv[i], "--log") == 0)
			sLogPath = argv[i + 1];
		else if (strcmp(argv[i], "--report") == 0)
			sReportPath = argv[i + 1];
		else if (strcmp(argv[i], "--shim") == 0)
			shimPath = argv[i + 1];
		else if (strcmp(argv[i], "--port") == 0)
			port = atoi(argv[i + 1]);
		else
			return Usage();
	}
	if (argc % 2 == 0 || sRoot == NULL || sLogPath == NULL || sReportPath == NULL)
		return Usage();
	if (shimPath != NULL) {
		size_t length;
		char* text = ReadWhole(shimPath, &length);
		if (text == NULL) {
			fprintf(stderr, "rb_httpd: cannot read %s\n", shimPath);
			return 1;
		}
		static const char kOpen[] = "<script>", kClose[] = "</script>";
		sShimLength = strlen(kOpen) + length + strlen(kClose);
		sShim = malloc(sShimLength);
		memcpy(sShim, kOpen, strlen(kOpen));
		memcpy(sShim + strlen(kOpen), text, length);
		memcpy(sShim + strlen(kOpen) + length, kClose, strlen(kClose));
		free(text);
	}
	clock_gettime(CLOCK_MONOTONIC, &sStart);
	signal(SIGPIPE, SIG_IGN);
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_handler = OnSignal;
	sigaction(SIGTERM, &action, NULL);
	sigaction(SIGINT, &action, NULL);

	int listener = socket(AF_INET, SOCK_STREAM, 0);
	int one = 1;
	setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in address;
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_port = htons((uint16_t)port);
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (listener < 0 || bind(listener, (struct sockaddr*)&address, sizeof(address)) != 0
		|| listen(listener, BACKLOG) != 0) {
		fprintf(stderr, "rb_httpd: cannot listen on 127.0.0.1:%d: %s\n", port, strerror(errno));
		return 1;
	}
	socklen_t addressLength = sizeof(address);
	getsockname(listener, (struct sockaddr*)&address, &addressLength);
	fcntl(listener, F_SETFL, fcntl(listener, F_GETFL) | O_NONBLOCK);
	printf("rb_httpd listening 127.0.0.1:%d\n", ntohs(address.sin_port));
	fflush(stdout);

	static Connection connections[MAX_CONNECTIONS];
	for (int i = 0; i < MAX_CONNECTIONS; i++)
		connections[i].fd = -1;
	struct pollfd fds[MAX_CONNECTIONS + 1];
	int slot[MAX_CONNECTIONS + 1];
	while (!sStop) {
		int count = 0;
		fds[count].fd = listener;
		fds[count].events = POLLIN;
		slot[count++] = -1;
		for (int i = 0; i < MAX_CONNECTIONS; i++) {
			if (connections[i].fd < 0)
				continue;
			fds[count].fd = connections[i].fd;
			fds[count].events = connections[i].out != NULL ? POLLOUT : POLLIN;
			slot[count++] = i;
		}
		int ready = poll(fds, count, -1);
		if (ready < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		for (int k = 0; k < count; k++) {
			if (fds[k].revents == 0)
				continue;
			if (slot[k] < 0) {
				for (;;) {
					int fd = accept(listener, NULL, NULL);
					if (fd < 0)
						break;
					int i = 0;
					while (i < MAX_CONNECTIONS && connections[i].fd >= 0)
						i++;
					if (i == MAX_CONNECTIONS) {
						close(fd);
						continue;
					}
					fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
					setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
					connections[i].fd = fd;
				}
				continue;
			}
			Connection* c = &connections[slot[k]];
			if (c->out != NULL) {
				ssize_t n = send(c->fd, c->out + c->outSent, c->outLength - c->outSent, 0);
				if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
					continue;
				if (n <= 0) {
					CloseConnection(c);
					continue;
				}
				c->outSent += n;
				if (c->outSent < c->outLength)
					continue;
				free(c->out);
				c->out = NULL;
				if (c->closeAfter) {
					CloseConnection(c);
					continue;
				}
				// A pipelined request may already be buffered.
				if (ProcessInput(c) < 0)
					CloseConnection(c);
				continue;
			}
			if (c->inSize - c->inLength < 65536) {
				c->inSize = c->inSize * 2 + 65536;
				c->in = realloc(c->in, c->inSize);
			}
			ssize_t n = recv(c->fd, c->in + c->inLength, c->inSize - c->inLength, 0);
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
				continue;
			if (n <= 0) {
				CloseConnection(c);
				continue;
			}
			c->inLength += n;
			if (ProcessInput(c) < 0)
				CloseConnection(c);
		}
	}
	printf("rb_httpd served %ld request(s), %ld missing\n", sRequests, sMissing);
	return 0;
}
