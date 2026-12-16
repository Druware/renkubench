/**
 * @file rb_sentinel.c
 * @brief Throttle sentinel (SPEC §6.3): SHA-256 throughput over a 16 KiB buffer.
 *
 * Fixed work, single-threaded, L1-resident, portable C (no ISA-specific
 * crypto instructions). The timed loop calls nothing in libroot: the number
 * of passes is calibrated first (untimed), then that fixed work is timed with
 * CLOCK_MONOTONIC read only before and after. A libroot patch therefore
 * cannot move the sentinel.
 *
 * Usage:
 *   rb_sentinel [--seconds S]           timed run of about S seconds (default 3)
 *   rb_sentinel --threads N --seconds S warm-up: N threads busy for S seconds
 *   rb_sentinel --selftest              check the SHA-256 implementation
 * Output (one line): sentinel mbps=<MB/s, 1 MB = 1e6 bytes> bytes=<N> seconds=<S> threads=<T>
 * Exit status: 0 on success, 1 on a failed self-test, 2 on bad arguments.
 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BUFFER_SIZE 16384

static const uint32_t kK[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
	0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
	0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
	0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
	0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
	0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
	0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
	0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
	0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define ROTR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

/** @brief One SHA-256 compression of a 64-byte block into @p state. */
static void
compress(uint32_t state[8], const unsigned char* block)
{
	uint32_t w[64], a, b, c, d, e, f, g, h;
	int i;
	for (i = 0; i < 16; i++) {
		w[i] = ((uint32_t)block[4 * i] << 24) | ((uint32_t)block[4 * i + 1] << 16)
			| ((uint32_t)block[4 * i + 2] << 8) | (uint32_t)block[4 * i + 3];
	}
	for (i = 16; i < 64; i++) {
		uint32_t s0 = ROTR(w[i - 15], 7) ^ ROTR(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ROTR(w[i - 2], 17) ^ ROTR(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = state[0]; b = state[1]; c = state[2]; d = state[3];
	e = state[4]; f = state[5]; g = state[6]; h = state[7];
	for (i = 0; i < 64; i++) {
		uint32_t t1 = h + (ROTR(e, 6) ^ ROTR(e, 11) ^ ROTR(e, 25))
			+ ((e & f) ^ (~e & g)) + kK[i] + w[i];
		uint32_t t2 = (ROTR(a, 2) ^ ROTR(a, 13) ^ ROTR(a, 22))
			+ ((a & b) ^ (a & c) ^ (b & c));
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	state[0] += a; state[1] += b; state[2] += c; state[3] += d;
	state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}


/** @brief Full SHA-256 of @p length bytes (padding done in a local tail buffer). */
static void
sha256(const unsigned char* data, size_t length, uint32_t state[8])
{
	static const uint32_t kInit[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372,
		0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
	unsigned char tail[128];
	size_t full = length / 64 * 64, rest = length - full, i, tailLength;
	uint64_t bits = (uint64_t)length * 8;
	for (i = 0; i < 8; i++)
		state[i] = kInit[i];
	for (i = 0; i < full; i += 64)
		compress(state, data + i);
	for (i = 0; i < rest; i++)
		tail[i] = data[full + i];
	tail[rest] = 0x80;
	tailLength = rest + 1 <= 56 ? 64 : 128;
	for (i = rest + 1; i < tailLength - 8; i++)
		tail[i] = 0;
	for (i = 0; i < 8; i++)
		tail[tailLength - 8 + i] = (unsigned char)(bits >> (56 - 8 * i));
	for (i = 0; i < tailLength; i += 64)
		compress(state, tail + i);
}


static double
now_seconds(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}


static unsigned char sBuffer[BUFFER_SIZE];
static volatile uint32_t sSink;

/** @brief @p passes hashes of the 16 KiB buffer; each pass feeds the next. */
static void
work(unsigned char* buffer, uint64_t passes)
{
	uint32_t state[8] = {0};
	uint64_t pass;
	for (pass = 0; pass < passes; pass++) {
		sha256(buffer, BUFFER_SIZE, state);
		buffer[pass % BUFFER_SIZE] ^= (unsigned char)state[0];
	}
	sSink = state[0];
}


struct warm_args {
	double seconds;
};

static void*
warm_thread(void* data)
{
	struct warm_args* args = data;
	unsigned char* buffer = malloc(BUFFER_SIZE);
	double end = now_seconds() + args->seconds;
	if (buffer == NULL)
		return NULL;
	memcpy(buffer, sBuffer, BUFFER_SIZE);
	while (now_seconds() < end)
		work(buffer, 16);
	free(buffer);
	return NULL;
}


static int
selftest(void)
{
	static const uint32_t kAbc[8] = {0xba7816bf, 0x8f01cfea, 0x414140de,
		0x5dae2223, 0xb00361a3, 0x96177a9c, 0xb410ff61, 0xf20015ad};
	static const uint32_t kEmpty[8] = {0xe3b0c442, 0x98fc1c14, 0x9afbf4c8,
		0x996fb924, 0x27ae41e4, 0x649b934c, 0xa495991b, 0x7852b855};
	uint32_t state[8];
	sha256((const unsigned char*)"abc", 3, state);
	if (memcmp(state, kAbc, sizeof(state)) != 0)
		return 1;
	sha256((const unsigned char*)"", 0, state);
	if (memcmp(state, kEmpty, sizeof(state)) != 0)
		return 1;
	printf("selftest ok\n");
	return 0;
}


int
main(int argc, char** argv)
{
	double seconds = 3;
	int threads = 0, i;
	uint64_t passes, calibration;
	double start, elapsed;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--selftest") == 0)
			return selftest();
		if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc)
			seconds = atof(argv[++i]);
		else if (strcmp(argv[i], "--threads") == 0 && i + 1 < argc)
			threads = atoi(argv[++i]);
		else {
			fprintf(stderr, "usage: rb_sentinel [--seconds S] [--threads N] [--selftest]\n");
			return 2;
		}
	}
	if (seconds <= 0 || seconds > 3600 || threads < 0 || threads > 1024) {
		fprintf(stderr, "rb_sentinel: bad --seconds or --threads\n");
		return 2;
	}
	for (i = 0; i < BUFFER_SIZE; i++)
		sBuffer[i] = (unsigned char)(i * 31 + 7);

	if (threads > 0) {
		pthread_t* ids = calloc((size_t)threads, sizeof(pthread_t));
		struct warm_args args = { seconds };
		if (ids == NULL)
			return 1;
		start = now_seconds();
		for (i = 0; i < threads; i++)
			pthread_create(&ids[i], NULL, warm_thread, &args);
		for (i = 0; i < threads; i++)
			pthread_join(ids[i], NULL);
		elapsed = now_seconds() - start;
		printf("warmup seconds=%.3f threads=%d\n", elapsed, threads);
		free(ids);
		return 0;
	}

	/* Calibration (untimed for the result): double the passes until 50 ms. */
	calibration = 4;
	for (;;) {
		start = now_seconds();
		work(sBuffer, calibration);
		elapsed = now_seconds() - start;
		if (elapsed >= 0.05 || calibration >= ((uint64_t)1 << 40))
			break;
		calibration *= 2;
	}
	passes = (uint64_t)(calibration * (seconds / (elapsed > 0 ? elapsed : 1e-9)));
	if (passes < 1)
		passes = 1;

	/* Timed fixed work: no library calls between the two clock reads. */
	start = now_seconds();
	work(sBuffer, passes);
	elapsed = now_seconds() - start;

	printf("sentinel mbps=%.2f bytes=%llu seconds=%.3f threads=1\n",
		(double)passes * BUFFER_SIZE / elapsed / 1e6,
		(unsigned long long)passes * BUFFER_SIZE, elapsed);
	return 0;
}
