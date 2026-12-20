#pragma once
#ifndef LIFT_H
#define LIFT_H

#include "_lift_export.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif // __cplusplus

typedef struct LiftOptions {
    const char* program;
    const char* const* args;
    int argCount;
    int noPrompt; // not working on windows
} LiftOptions;

LIFT_API bool liftIsElevated(void);
LIFT_API int liftRun(const LiftOptions* options, int* outExitCode);
LIFT_API int liftRunRelay(int argc, char** argv);

#ifdef __cplusplus
}
#endif // __cplusplus

#endif // LIFT_H