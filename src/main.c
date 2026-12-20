#include "lift.h"
#include <rcm/buildInfo.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static const char* const optHelp[] = {"--help", "-h", "/help", NULL};
static const char* const optVersion[] = {"--version", "-v", "/version", NULL};
static const char* const optInfo[] = {"--info", "/info", NULL};
static const char* const optNoPrompt[] = {"--no-prompt", "-n", "/n", "/noPrompt", NULL};

static bool isOpt(const char* arg, const char* const* names) {
    for (; *names; ++names) {
        if (strcmp(arg, *names) == 0) {
            return true;
        }
    }
    return false;
}

static void printUsage(FILE* stream) {
    fprintf(stream,
            "Usage:\n"
            "  lift [-n|--no-prompt|/n|/noPrompt] <command> [args...]\n"
            "  lift --version | -v | /version\n"
            "  lift --info | /info\n"
            "  lift --help | -h | /help\n");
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

    if (isOpt(argv[1], optHelp)) {
        printUsage(stdout);
        return 0;
    }

    if (isOpt(argv[1], optVersion)) {
        printVersion();
        return 0;
    }

    if (isOpt(argv[1], optInfo)) {
        printInfo();
        return 0;
    }

    int argi = 1;
    int noPrompt = 0;
    if (isOpt(argv[1], optNoPrompt)) {
        noPrompt = 1;
        argi = 2;
    }
    if (argi >= argc) {
        fprintf(stderr, "lift: missing command operand\n");
        printUsage(stderr);
        return 1;
    }

    LiftOptions options;
    options.program = argv[argi];
    options.args = (const char* const*)(argv + argi + 1);
    options.argCount = argc - argi - 1;
    options.noPrompt = noPrompt;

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
