/*
 * selftest.c — functional self-test for qnxtest.
 *
 * Runs on QNX 8.0 (QEMU x86_64 target) at the end of system startup.
 * Every check prints one machine-parseable line:
 *
 *     CHECK <name> PASS|FAIL <detail>
 *
 * and the program finishes with exactly one summary line:
 *
 *     SELFTEST_RESULT PASS|FAIL
 *
 * The host tool (qnxtest.sh) parses these lines out of the serial log.
 * Exit status is 0 when all checks pass, 1 otherwise.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/utsname.h>

static int failures = 0;
static int checks = 0;

static void check(int ok, const char *name, const char *detail)
{
    checks++;
    printf("CHECK %s %s %s\n", name, ok ? "PASS" : "FAIL",
           detail != NULL ? detail : "");
    fflush(stdout);
    if (!ok)
        failures++;
}

/* Standard CRC-32 (IEEE 802.3, reflected) — test vector "123456789" -> 0xCBF43926. */
static uint32_t crc32_ieee(const unsigned char *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    int bit;

    for (i = 0; i < len; i++) {
        crc ^= data[i];
        for (bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int)(crc & 1u));
    }
    return crc ^ 0xFFFFFFFFu;
}

static void *worker(void *arg)
{
    long *slot = (long *)arg;
    *slot = 6 * 7; /* unmistakable value the main thread verifies after join */
    return NULL;
}

int main(void)
{
    char detail[256];

    printf("QNXTEST_SELFTEST_BEGIN\n");
    fflush(stdout);

    /* ---- 1. OS identity: we really are running on QNX 8.x ------------- */
    {
        struct utsname un;
        if (uname(&un) == 0) {
            snprintf(detail, sizeof(detail), "sysname=%s release=%s machine=%s",
                     un.sysname, un.release, un.machine);
            check(strcmp(un.sysname, "QNX") == 0 && un.release[0] == '8',
                  "uname", detail);
        } else {
            check(0, "uname", "uname() failed");
        }
    }

    /* ---- 2. Deterministic computation --------------------------------- */
    {
        /* Sum of 1..1,000,000 and iterative Fibonacci(40). */
        int64_t sum = 0;
        int64_t a = 0, b = 1;
        int i;
        for (i = 1; i <= 1000000; i++)
            sum += i;
        for (i = 0; i < 40; i++) {
            int64_t t = a + b;
            a = b;
            b = t;
        }
        snprintf(detail, sizeof(detail), "sum=%lld fib40=%lld",
                 (long long)sum, (long long)a);
        check(sum == 500000500000LL && a == 102334155LL, "compute", detail);
    }

    /* ---- 3. CRC-32 against the standard test vector -------------------- */
    {
        static const unsigned char vec[] = "123456789";
        uint32_t crc = crc32_ieee(vec, 9);
        snprintf(detail, sizeof(detail), "crc32(\"123456789\")=0x%08lx expect=0xcbf43926",
                 (unsigned long)crc);
        check(crc == 0xCBF43926u, "crc32", detail);
    }

    /* ---- 4. Memory pattern fill + verify (1 MiB) ----------------------- */
    {
        const size_t n = 1u << 20;
        unsigned char *buf = (unsigned char *)malloc(n);
        int ok = (buf != NULL);
        if (ok) {
            size_t i;
            for (i = 0; i < n; i++)
                buf[i] = (unsigned char)(i * 31u + 7u);
            for (i = 0; i < n; i++) {
                if (buf[i] != (unsigned char)(i * 31u + 7u)) {
                    ok = 0;
                    break;
                }
            }
            free(buf);
        }
        snprintf(detail, sizeof(detail), "bytes=%zu pattern=i*31+7", n);
        check(ok, "memory", detail);
    }

    /* ---- 5. Monotonic clock advances across a sleep -------------------- */
    {
        struct timespec t0, t1;
        int ok = 0;
        long delta_ms = -1;
        if (clock_gettime(CLOCK_MONOTONIC, &t0) == 0) {
            struct timespec req = { 0, 50 * 1000 * 1000 }; /* 50 ms */
            nanosleep(&req, NULL);
            if (clock_gettime(CLOCK_MONOTONIC, &t1) == 0) {
                delta_ms = (long)(t1.tv_sec - t0.tv_sec) * 1000L
                         + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
                /* Generous lower bound: emulation timing is not wall-clock exact. */
                ok = (delta_ms >= 40);
            }
        }
        snprintf(detail, sizeof(detail), "slept_ms=%ld", delta_ms);
        check(ok, "monotonic_clock", detail);
    }

    /* ---- 6. Thread create/join round-trip ------------------------------ */
    {
        pthread_t th;
        long slot = 0;
        int ok = (pthread_create(&th, NULL, worker, &slot) == 0);
        if (ok)
            ok = (pthread_join(th, NULL) == 0 && slot == 42);
        snprintf(detail, sizeof(detail), "worker_result=%ld expect=42", slot);
        check(ok, "pthread", detail);
    }

    printf("SELFTEST_CHECKS %d/%d passed\n", checks - failures, checks);
    printf("SELFTEST_RESULT %s\n", failures == 0 ? "PASS" : "FAIL");
    fflush(stdout);
    return failures == 0 ? 0 : 1;
}
