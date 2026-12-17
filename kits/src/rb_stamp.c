/**
 * @file rb_stamp.c
 * @brief Boot stamp helper (SPEC §2.3, §5.4.5), run from the user's UserBootscript.
 *
 * Writes "<system_time() in us> <boot id>" to the given file, atomically
 * (temporary file, then rename). The boot id is system_info.boot_time in
 * seconds, the same value renkubench uses to tell boots apart, so the engine
 * can refuse a stamp written in an earlier boot. The parent directory is
 * created if missing (one level).
 *
 * Usage: rb_stamp <stamp file>. Exit status 0 on success, 1 on error, 2 on usage.
 */
#include <OS.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

int
main(int argc, char** argv)
{
	bigtime_t now = system_time();
	system_info info;
	char temporary[1024];
	char directory[1024];
	char* slash;
	FILE* file;

	if (argc != 2) {
		fprintf(stderr, "usage: rb_stamp <stamp file>\n");
		return 2;
	}
	if (get_system_info(&info) != B_OK)
		return 1;
	snprintf(directory, sizeof(directory), "%s", argv[1]);
	slash = strrchr(directory, '/');
	if (slash != NULL && slash != directory) {
		*slash = '\0';
		if (mkdir(directory, 0755) != 0 && errno != EEXIST)
			return 1;
	}
	snprintf(temporary, sizeof(temporary), "%s.tmp", argv[1]);
	file = fopen(temporary, "w");
	if (file == NULL)
		return 1;
	fprintf(file, "%lld %lld\n", (long long)now, (long long)(info.boot_time / 1000000));
	if (fclose(file) != 0 || rename(temporary, argv[1]) != 0)
		return 1;
	return 0;
}
