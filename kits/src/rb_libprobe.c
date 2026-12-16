/**
 * @file rb_libprobe.c
 * @brief Overlay proof helper (SPEC §2.3, §7.2): which library files does a child map?
 *
 * Started by the engine with the same environment as the benchmarks of a
 * block (for side B with the overlay LIBRARY_PATH). Loads each library named
 * on the command line with dlopen() (so the runtime loader resolves it with
 * that environment), then lists every image mapped into this team with
 * get_next_image_info(). libroot.so is always mapped (it is loaded with the
 * program). The engine hashes the listed files.
 *
 * Usage: rb_libprobe <library name>...
 * Output: "load <name> ok" or "load <name> failed: <error>" per name, then
 *         "image <path>" per mapped image. Exit status 0, or 1 if a load failed.
 */
#include <OS.h>
#include <dlfcn.h>
#include <image.h>
#include <stdio.h>

int
main(int argc, char** argv)
{
	int status = 0;
	int i;
	int32 cookie = 0;
	image_info info;

	for (i = 1; i < argc; i++) {
		void* handle = dlopen(argv[i], RTLD_NOW);
		if (handle == NULL) {
			const char* error = dlerror();
			printf("load %s failed: %s\n", argv[i], error != NULL ? error : "unknown error");
			status = 1;
		} else
			printf("load %s ok\n", argv[i]);
	}
	while (get_next_image_info(0, &cookie, &info) == B_OK)
		printf("image %s\n", info.name);
	return status;
}
