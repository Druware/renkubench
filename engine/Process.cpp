/**
 * @file Process.cpp
 * @brief fork/exec with captured stdout.
 */
#include "Process.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace rb {

int
RunAndCapture(const std::vector<std::string>& argv, std::string* output)
{
	output->clear();
	if (argv.empty())
		return -1;

	int pipeFds[2];
	if (pipe(pipeFds) != 0)
		return -1;

	std::vector<char*> args;
	for (const std::string& arg : argv)
		args.push_back(const_cast<char*>(arg.c_str()));
	args.push_back(nullptr);

	pid_t child = fork();
	if (child < 0) {
		close(pipeFds[0]);
		close(pipeFds[1]);
		return -1;
	}
	if (child == 0) {
		int nullFd = open("/dev/null", O_RDWR);
		if (nullFd >= 0) {
			dup2(nullFd, STDIN_FILENO);
			dup2(nullFd, STDERR_FILENO);
		}
		dup2(pipeFds[1], STDOUT_FILENO);
		close(pipeFds[0]);
		close(pipeFds[1]);
		execvp(args[0], args.data());
		_exit(127);
	}

	close(pipeFds[1]);
	char buffer[4096];
	for (;;) {
		ssize_t count = read(pipeFds[0], buffer, sizeof(buffer));
		if (count > 0)
			output->append(buffer, static_cast<size_t>(count));
		else if (count == 0 || errno != EINTR)
			break;
	}
	close(pipeFds[0]);

	int status;
	while (waitpid(child, &status, 0) < 0) {
		if (errno != EINTR)
			return -1;
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}


std::string
FindInPath(const std::string& name)
{
	const char* path = getenv("PATH");
	if (path == nullptr)
		return std::string();
	std::string list(path);
	size_t start = 0;
	while (start <= list.size()) {
		size_t end = list.find(':', start);
		if (end == std::string::npos)
			end = list.size();
		std::string directory = list.substr(start, end - start);
		if (!directory.empty()) {
			std::string candidate = directory + "/" + name;
			struct stat info;
			if (stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode)
				&& access(candidate.c_str(), X_OK) == 0)
				return candidate;
		}
		start = end + 1;
	}
	return std::string();
}

}	// namespace rb
