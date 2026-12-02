/* aafi_test.h — tiny shared assert helper for the aafi test suite.
 *
 * Each test is its own binary. AAFI_CHECK counts a check and records
 * a failure; aafi_test_finish prints the totals and returns the
 * process exit code (0 = all passed).
 */
#ifndef AAFI_TEST_H
#define AAFI_TEST_H

#include <stdio.h>

static int aafi_test_failures = 0;
static int aafi_test_checks = 0;

#define AAFI_CHECK(cond)                                                     \
    do {                                                                     \
        aafi_test_checks++;                                                  \
        if (!(cond)) {                                                       \
            aafi_test_failures++;                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

#define AAFI_CHECK_MSG(cond, ...)                                           \
    do {                                                                     \
        aafi_test_checks++;                                                  \
        if (!(cond)) {                                                       \
            aafi_test_failures++;                                            \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);             \
            fprintf(stderr, __VA_ARGS__);                                    \
            fprintf(stderr, "\n");                                           \
        }                                                                    \
    } while (0)

static int aafi_test_finish(const char *name)
{
    printf("%s: %d checks, %d failures\n", name, aafi_test_checks,
           aafi_test_failures);
    return aafi_test_failures == 0 ? 0 : 1;
}

#endif /* AAFI_TEST_H */
