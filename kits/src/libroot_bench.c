/**
 * @file libroot_bench.c
 * @brief Timing of libroot's string/memory functions and its malloc.
 *
 * Out-of-tree benchmark for the RenkuOS Raspberry Pi 4 baseline
 * (build-arm64/rpi4/bench/SPEC.md, gap 1.3(b)). It measures:
 *
 * - memcpy, memset, memmove, strlen, strcmp and memchr at 16 B, 256 B,
 *   4 KiB, 64 KiB, 1 MiB and 16 MiB, reported as GB/s (1 GB = 1e9 bytes)
 *   and ns per call;
 * - malloc+free pairs of 16, 64, 256 and 4096 B with 1 and with 4 threads,
 *   reported as million pairs per second (all threads together) and ns per
 *   pair (per thread);
 * - a realloc grow pattern (a buffer grown by 256 B steps up to 256 KiB, as a
 *   string builder would), reported as ns per realloc.
 *
 * Method, for every measurement:
 * 1. Calibrate: double the amount of work until one pass takes at least
 *    the pass time (20 ms with --quick, 100 ms otherwise). This also warms
 *    up caches, TLB and the heap.
 * 2. Time PASSES passes of that work and report the best (shortest) one.
 *    The minimum is the least disturbed pass, so it is the most repeatable
 *    statistic for A/B comparisons.
 *
 * In the threaded malloc test, all threads wait on a barrier before every
 * pass, so they really run at the same time. A pass lasts from the barrier
 * until the slowest thread has finished.
 *
 * The library functions are called through volatile function pointers, so
 * the compiler can neither inline them nor drop calls whose result is
 * unused; results that are values (strlen, strcmp, memchr) are also folded
 * into a volatile sink.
 *
 * Output: one line per measurement, `name key=value ...`, parsed by
 * tools/parse.py. Usage: `libroot_bench [--quick]`.
 */

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/** Timed passes per measurement; the best one is reported. */
#define PASSES 5
/** Number of threads for the multi-threaded malloc test (the Pi 4 has 4 cores). */
#define MALLOC_THREADS 4
/** Pointers allocated before they are freed, per batch, in the malloc test. */
#define MALLOC_BATCH 1024
/** Largest size of the string/memory tests; the buffers hold this plus slack. */
#define MAX_SIZE (16u * 1024 * 1024)
/** Offset between source and destination for memmove (overlapping copy). */
#define MOVE_OFFSET 64

/** Minimum duration of one pass in ns (100 ms; 20 ms with --quick). */
static uint64_t sPassNs = 100000000;

/** Defeats dead-code elimination of results that are values. */
static volatile uintptr_t sSink;

static void* (*volatile pMemcpy)(void*, const void*, size_t) = memcpy;
static void* (*volatile pMemset)(void*, int, size_t) = memset;
static void* (*volatile pMemmove)(void*, const void*, size_t) = memmove;
static size_t (*volatile pStrlen)(const char*) = strlen;
static int (*volatile pStrcmp)(const char*, const char*) = strcmp;
static void* (*volatile pMemchr)(const void*, int, size_t) = memchr;
static void* (*volatile pMalloc)(size_t) = malloc;
static void (*volatile pFree)(void*) = free;
static void* (*volatile pRealloc)(void*, size_t) = realloc;

/** Source and destination buffers, MAX_SIZE + MOVE_OFFSET bytes each, 64 B aligned. */
static char* sSrc;
static char* sDst;


/** @brief Monotonic time in nanoseconds. */
static uint64_t
now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}


/** A piece of work to time: run(arg, count) does `count` units of it. */
typedef void (*work_function)(void* arg, uint64_t count);


/**
 * @brief Find the work count for one pass, then time PASSES passes.
 * @param[out] count  the number of units in one pass
 * @return the shortest pass in ns.
 */
static uint64_t
best_pass(work_function run, void* arg, uint64_t* count)
{
	uint64_t n = 1;
	for (;;) {
		uint64_t start = now_ns();
		run(arg, n);
		if (now_ns() - start >= sPassNs)
			break;
		n *= 2;
	}

	uint64_t best = UINT64_MAX;
	for (int pass = 0; pass < PASSES; pass++) {
		uint64_t start = now_ns();
		run(arg, n);
		uint64_t elapsed = now_ns() - start;
		if (elapsed < best)
			best = elapsed;
	}
	*count = n;
	return best;
}


// #pragma mark - string and memory functions


/** The string/memory functions under test. */
enum op { OP_MEMCPY, OP_MEMSET, OP_MEMMOVE, OP_STRLEN, OP_STRCMP, OP_MEMCHR };

static const char* const kOpNames[] = {
	"memcpy", "memset", "memmove", "strlen", "strcmp", "memchr"
};

/** Argument of run_op(): which function, on how many bytes. */
struct op_args {
	enum op op;
	size_t size;
};


/**
 * @brief Prepare the buffers so that one call of @p op processes @p size bytes.
 *
 * strlen and strcmp see a string of size - 1 non-zero bytes plus the
 * terminator (strcmp compares two equal strings, the worst case); memchr
 * searches for a byte that is only in the last position.
 */
static void
prepare(enum op op, size_t size)
{
	memset(sSrc, 'a', MAX_SIZE + MOVE_OFFSET);
	memset(sDst, 'a', MAX_SIZE + MOVE_OFFSET);
	if (op == OP_STRLEN || op == OP_STRCMP) {
		sSrc[size - 1] = '\0';
		sDst[size - 1] = '\0';
	} else if (op == OP_MEMCHR) {
		sSrc[size - 1] = 'z';
	}
}


/** @brief work_function: call the function @p count times. */
static void
run_op(void* data, uint64_t count)
{
	const struct op_args* args = data;
	const size_t size = args->size;
	uintptr_t acc = 0;

	for (uint64_t i = 0; i < count; i++) {
		switch (args->op) {
			case OP_MEMCPY:
				pMemcpy(sDst, sSrc, size);
				break;
			case OP_MEMSET:
				pMemset(sDst, (int)(i & 0x7f) | 1, size);
				break;
			case OP_MEMMOVE:
				// Overlapping, destination above source: a backward copy.
				pMemmove(sSrc + MOVE_OFFSET, sSrc, size);
				break;
			case OP_STRLEN:
				acc += pStrlen(sSrc);
				break;
			case OP_STRCMP:
				acc += (uintptr_t)pStrcmp(sSrc, sDst);
				break;
			case OP_MEMCHR:
				acc += (uintptr_t)pMemchr(sSrc, 'z', size);
				break;
		}
	}
	sSink += acc;
}


/** @brief Time one string/memory function at one size and print a result line. */
static void
bench_op(enum op op, size_t size)
{
	struct op_args args = { op, size };
	uint64_t count;

	prepare(op, size);
	uint64_t best = best_pass(run_op, &args, &count);

	double nsPerOp = (double)best / (double)count;
	double gbPerSec = (double)size / nsPerOp;	// bytes per ns == GB/s
	printf("%s size=%zu gbps=%.3f ns_op=%.2f\n", kOpNames[op], size, gbPerSec,
		nsPerOp);
	fflush(stdout);
}


// #pragma mark - malloc


/** @brief Do @p pairs malloc+free pairs of @p size bytes, in batches of MALLOC_BATCH. */
static void
malloc_pairs(size_t size, uint64_t pairs)
{
	void* blocks[MALLOC_BATCH];

	for (uint64_t done = 0; done < pairs; done += MALLOC_BATCH) {
		for (int i = 0; i < MALLOC_BATCH; i++) {
			blocks[i] = pMalloc(size);
			if (blocks[i] == NULL) {
				fprintf(stderr, "malloc(%zu) failed\n", size);
				exit(1);
			}
			((volatile char*)blocks[i])[0] = (char)i;
		}
		for (int i = 0; i < MALLOC_BATCH; i++)
			pFree(blocks[i]);
	}
}


/** @brief work_function for the calibration: @p count batches, one thread. */
static void
run_malloc(void* data, uint64_t count)
{
	malloc_pairs(*(const size_t*)data, count * MALLOC_BATCH);
}


/** State shared by the threads of one threaded malloc measurement. */
struct malloc_shared {
	size_t size;				/**< allocation size */
	uint64_t pairs;				/**< malloc+free pairs per thread per pass */
	pthread_barrier_t start;	/**< all threads start a pass together */
	pthread_barrier_t end;		/**< the main thread reads the clock after this */
};


/** @brief Thread body: PASSES passes, each started and ended on the barriers. */
static void*
malloc_thread(void* data)
{
	struct malloc_shared* shared = data;

	for (int pass = 0; pass < PASSES; pass++) {
		pthread_barrier_wait(&shared->start);
		malloc_pairs(shared->size, shared->pairs);
		pthread_barrier_wait(&shared->end);
	}
	return NULL;
}


/**
 * @brief Time malloc+free pairs of @p size bytes with @p threads threads and
 *        print a result line.
 *
 * The pairs per thread and pass come from a single-threaded calibration.
 * The main thread takes part in the barriers and times each pass from the
 * start barrier to the end barrier (when the slowest thread is done). The
 * best pass gives ns_op (per pair, per thread) and mops (all threads).
 */
static void
bench_malloc(size_t size, int threads)
{
	uint64_t batches;
	best_pass(run_malloc, &size, &batches);	// calibration and warm-up

	struct malloc_shared shared;
	shared.size = size;
	shared.pairs = batches * MALLOC_BATCH;
	pthread_barrier_init(&shared.start, NULL, threads + 1);
	pthread_barrier_init(&shared.end, NULL, threads + 1);

	pthread_t tids[MALLOC_THREADS];
	for (int t = 0; t < threads; t++) {
		if (pthread_create(&tids[t], NULL, malloc_thread, &shared) != 0) {
			fprintf(stderr, "pthread_create failed\n");
			exit(1);
		}
	}

	uint64_t best = UINT64_MAX;
	for (int pass = 0; pass < PASSES; pass++) {
		pthread_barrier_wait(&shared.start);
		uint64_t start = now_ns();
		pthread_barrier_wait(&shared.end);
		uint64_t elapsed = now_ns() - start;
		if (elapsed < best)
			best = elapsed;
	}
	for (int t = 0; t < threads; t++)
		pthread_join(tids[t], NULL);
	pthread_barrier_destroy(&shared.start);
	pthread_barrier_destroy(&shared.end);

	double mopsPerSec = (double)shared.pairs * threads * 1000.0 / (double)best;
	double nsPerPair = (double)best / (double)shared.pairs;
	printf("malloc size=%zu threads=%d mops=%.3f ns_op=%.2f\n", size, threads,
		mopsPerSec, nsPerPair);
	fflush(stdout);
}


// #pragma mark - realloc


/** Reallocs in one round of the grow pattern: 256 B to 256 KiB in 256 B steps. */
#define REALLOC_STEPS 1024


/**
 * @brief work_function: @p count rounds of growing one buffer by 256 B steps
 *        from 256 B to 256 KiB with realloc, writing the new last byte each step.
 */
static void
run_realloc(void* data, uint64_t count)
{
	const size_t step = 256;
	(void)data;

	for (uint64_t r = 0; r < count; r++) {
		char* p = NULL;
		for (size_t size = step; size <= REALLOC_STEPS * step; size += step) {
			char* q = pRealloc(p, size);
			if (q == NULL) {
				fprintf(stderr, "realloc(%zu) failed\n", size);
				exit(1);
			}
			p = q;
			p[size - 1] = (char)size;
		}
		sSink += (uintptr_t)p[REALLOC_STEPS * step - 1];
		pFree(p);
	}
}


/** @brief Time the realloc grow pattern and print a result line. */
static void
bench_realloc(void)
{
	uint64_t rounds;
	uint64_t best = best_pass(run_realloc, NULL, &rounds);

	printf("realloc grow=256..262144 step=256 ns_op=%.2f\n",
		(double)best / (double)(rounds * REALLOC_STEPS));
	fflush(stdout);
}


int
main(int argc, char** argv)
{
	static const size_t kSizes[] = {
		16, 256, 4 * 1024, 64 * 1024, 1024 * 1024, MAX_SIZE
	};
	static const size_t kMallocSizes[] = { 16, 64, 256, 4096 };
	int quick = 0;

	if (argc == 2 && strcmp(argv[1], "--quick") == 0)
		quick = 1;
	else if (argc != 1) {
		fprintf(stderr, "usage: %s [--quick]\n", argv[0]);
		return 1;
	}
	if (quick)
		sPassNs = 20000000;

	if (posix_memalign((void**)&sSrc, 64, MAX_SIZE + MOVE_OFFSET) != 0
		|| posix_memalign((void**)&sDst, 64, MAX_SIZE + MOVE_OFFSET) != 0) {
		fprintf(stderr, "out of memory\n");
		return 1;
	}

	printf("libroot_bench mode=%s passes=%d pass_ms=%d\n",
		quick ? "quick" : "full", PASSES, (int)(sPassNs / 1000000));
	for (int op = OP_MEMCPY; op <= OP_MEMCHR; op++) {
		for (size_t i = 0; i < sizeof(kSizes) / sizeof(kSizes[0]); i++)
			bench_op((enum op)op, kSizes[i]);
	}
	for (size_t i = 0; i < sizeof(kMallocSizes) / sizeof(kMallocSizes[0]); i++) {
		bench_malloc(kMallocSizes[i], 1);
		bench_malloc(kMallocSizes[i], MALLOC_THREADS);
	}
	bench_realloc();

	free(sSrc);
	free(sDst);
	return 0;
}
