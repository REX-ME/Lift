#include "lift.h"
#include "liftInternal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr)                                                                         \
    do {                                                                                    \
        if (!(expr)) {                                                                      \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", #expr, __FILE__, __LINE__);               \
            abort();                                                                        \
        }                                                                                   \
    } while (0)

static void testCommandLineQuoting(void) {
    const char* args[] = {"simple", "with spaces", "quote\"here", "trail\\slash\\", "space slash\\", ""};
    char* cmd = liftBuildCommandLine("C:\\Program Files\\Tool\\app.exe", args, 6);
    CHECK(cmd != NULL);

    const char* expected =
        "\"C:\\Program Files\\Tool\\app.exe\" simple \"with spaces\" \"quote\\\"here\" trail\\slash\\ \"space slash\\\\\" \"\"";
    if (strcmp(cmd, expected) != 0) {
        fprintf(stderr, "Got:      [%s]\nExpected: [%s]\n", cmd, expected);
    }
    CHECK(strcmp(cmd, expected) == 0);
    free(cmd);
}

static void testInvalidOptions(void) {
    int exitCode = 0;
    CHECK(liftRun(NULL, &exitCode) == EINVAL);

    LiftOptions emptyProg = {NULL, NULL, 0, 0};
    CHECK(liftRun(&emptyProg, &exitCode) == EINVAL);

    LiftOptions validProg = {"echo", NULL, 0, 0};
    CHECK(liftRun(&validProg, NULL) == EINVAL);
}

static void testElevationQuery(void) {
    int elevated = liftIsElevated();
    CHECK(elevated == 0 || elevated == 1);
}

int main(void) {
    testCommandLineQuoting();
    testInvalidOptions();
    testElevationQuery();
    return 0;
}
