#pragma once
#ifndef LIFT_INTERNAL_H
#define LIFT_INTERNAL_H

#include <stddef.h>

char* liftBuildCommandLine(const char* program, const char* const* args, int argCount);
void liftQuoteArg(const char* arg, char* outBuf, size_t* inOutOffset, size_t capacity);

#endif // LIFT_INTERNAL_H