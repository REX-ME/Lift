#include "liftInternal.h"
#include "lift.h"

#include <stdlib.h>

void liftQuoteArg(const char* arg, char* outBuf, size_t* inOutOffset, size_t capacity) {
    size_t pos = *inOutOffset;
    int needsQuotes = 0;

    if (!arg || arg[0] == '\0') {
        needsQuotes = 1;
    } else {
        for (const char* p = arg; *p != '\0'; ++p) {
            if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\v' || *p == '"') {
                needsQuotes = 1;
                break;
            }
        }
    }

    #define EMIT_CHAR(ch)               \
    do {                                \
        if (outBuf && pos < capacity) { \
            outBuf[pos] = ch;           \
        }                               \
        ++pos;                          \
    } while(0)

    if (!needsQuotes) {
        for (const char* p = arg; *p != '\0'; ++p) {
            EMIT_CHAR(*p);
        }
        *inOutOffset = pos;
        return;
    }

    EMIT_CHAR('"');
    if (arg) {
        const char* p = arg;
        while (*p != '\0') {
            size_t backslashes = 0;
            while (*p == '\\') {
                ++backslashes;
                ++p;
            }

            if (*p == '\0') {
                for (size_t i = 0; i < backslashes * 2; ++i) {
                    EMIT_CHAR('\\');
                }
                break;
            } else if (*p == '"') {
                for (size_t i = 0; i < backslashes * 2 + 1; ++i) {
                    EMIT_CHAR('\\');
                }
                EMIT_CHAR('"');
                ++p;
            } else {
                for (size_t i = 0; i < backslashes; ++i) {
                    EMIT_CHAR('\\');
                }
                EMIT_CHAR(*p);
                ++p;
            }
        }
    }
    EMIT_CHAR('"');

    #undef EMIT_CHAR
    *inOutOffset = pos;
}

char* liftBuildCommandLine(const char* program, const char* const* args, int argCount) {
    if (!program || program[0] == '\0') {
        return NULL;
    }

    size_t required = 0;
    liftQuoteArg(program, NULL, &required, 0);
    for (int i = 0; i < argCount; ++i) {
        ++required;
        liftQuoteArg(args[i], NULL, &required, 0);
    }
    char* cmdLine = (char*)malloc(required + 1);
    if (!cmdLine) {
        return NULL;
    }

    size_t offset = 0;
    liftQuoteArg(program, cmdLine, &offset, required);
    for (int i = 0; i < argCount; ++i) {
        cmdLine[offset++] = ' ';
        liftQuoteArg(args[i], cmdLine, &offset, required);
    }
    cmdLine[offset] = '\0';
    return cmdLine;
}