#include "lift.h"
#include <rcm/buildInfo.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#ifdef WIN32_LEAN_AND_MEAN

#endif
static void printUsage(FILE* stream) {
    fprintf(stream,
            "Usage:\n"
            "  lift <command> [args...]\n"
            "  lift --version\n"
            "  lift --info\n"
            "  lift --help\n");
}

static void printVersion(void) {
    printf("Lift version is %s\n", LIFT_PROJECT_VERSION);
}

static void printInfo(void) {
    const char* buildType = (LIFT_BUILD_TYPE[0] != '\0') ? LIFT_BUILD_TYPE : "Unspecified";
    printf("Lift version is %s\n"
           "Build type %s\n"
           "On arch %s\n"
           "For %s\n"
           "By REX-ME\n",
           LIFT_PROJECT_VERSION,
           buildType,
           LIFT_SYSTEM_PROCESSOR,
           LIFT_SYSTEM_NAME);
}

int main(int argc, char** argv) {
    if (argc >= 2 && strcmp(argv[1], "--lift-relay") == 0) {
        return liftRunRelay(argc, argv);
    }

    if (argc < 2) {
        fprintf(stderr, "lift: missing command operand\n");
        printUsage(stderr);
        return 1;
    }

    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        printUsage(stdout);
        return 0;
    }

    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0) {
        printVersion();
        return 0;
    }

    if (strcmp(argv[1], "--info") == 0) {
        printInfo();
        return 0;
    }

    LiftOptions options;
    options.program = argv[1];
    options.args = (const char* const*)(argv + 2);
    options.argCount = argc - 2;
    options.noPrompt = 0;

    int exitCode = 0;
    int err = liftRun(&options, &exitCode);
    if (err != 0) {
        if (err == EPERM) {
            fprintf(stderr, "lift: insufficient privileges (binary must be owned by root with setuid bit 4755)\n");
        } else {
            fprintf(stderr, "lift: failed to execute '%s': %s\n", options.program, strerror(err));
        }
        return 126;
    }

    return exitCode;
}
