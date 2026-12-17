#include "lift.h"
#include "liftInternal.h"

#include <windows.h>
#include <shellapi.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static wchar_t* utf8ToWide(const char* utf8) {
    if (!utf8) {
        return NULL;
    }
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (len <= 0) {
        return NULL;
    }
    wchar_t* wide = (wchar_t*)malloc((size_t)len * sizeof(wchar_t));
    if (!wide) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide, len) <= 0) {
        free(wide);
        return NULL;
    }
    return wide;
}

static int winErrToErrno(DWORD winErr) {
    switch (winErr) {
        case ERROR_SUCCESS:
            return 0;
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
            return ENOENT;
        case ERROR_ACCESS_DENIED:
        case ERROR_CANCELLED:
            return EACCES;
        case ERROR_NOT_ENOUGH_MEMORY:
        case ERROR_OUTOFMEMORY:
            return ENOMEM;
        default:
            return EIO;
    }
}

int liftIsElevated(void) {
    BOOL isAdmin = FALSE;
    SID_IDENTIFIER_AUTHORITY ntAuth = SECURITY_NT_AUTHORITY;
    PSID adminGroup = NULL;

    if (AllocateAndInitializeSid(&ntAuth, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                 &adminGroup)) {
        CheckTokenMembership(NULL, adminGroup, &isAdmin);
        FreeSid(adminGroup);
    }
    return isAdmin ? 1 : 0;
}

static int runDirectProcess(const wchar_t* wideCmdLine, const wchar_t* wideCwd, HANDLE hIn, HANDLE hOut, HANDLE hErr,
                            int* outExitCode) {
    wchar_t* mutableCmd = _wcsdup(wideCmdLine);
    if (!mutableCmd) {
        return ENOMEM;
    }

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = hIn;
    si.hStdOutput = hOut;
    si.hStdError = hErr;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    BOOL ok = CreateProcessW(NULL, mutableCmd, NULL, NULL, TRUE, 0, NULL, wideCwd, &si, &pi);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    free(mutableCmd);

    if (!ok) {
        return winErrToErrno(err);
    }

    WaitForSingleObject(pi.hProcess, INFINITE);

    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    *outExitCode = (int)code;
    return 0;
}

int liftRunRelay(int argc, char** argv) {
    /* Expected: lift --lift-relay <pipeBase> <cwdUtf8> -- <program> [args...] */
    if (argc < 6 || strcmp(argv[4], "--") != 0) {
        return 126;
    }

    const char* pipeBase = argv[2];
    const char* cwdUtf8 = argv[3];

    char inName[256];
    char outName[256];
    char errName[256];
    snprintf(inName, sizeof(inName), "%s_in", pipeBase);
    snprintf(outName, sizeof(outName), "%s_out", pipeBase);
    snprintf(errName, sizeof(errName), "%s_err", pipeBase);

    wchar_t* wInName = utf8ToWide(inName);
    wchar_t* wOutName = utf8ToWide(outName);
    wchar_t* wErrName = utf8ToWide(errName);
    wchar_t* wCwd = (cwdUtf8[0] != '\0') ? utf8ToWide(cwdUtf8) : NULL;

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE hIn = CreateFileW(wInName, GENERIC_READ, 0, &sa, OPEN_EXISTING, 0, NULL);
    HANDLE hOut = CreateFileW(wOutName, GENERIC_WRITE, 0, &sa, OPEN_EXISTING, 0, NULL);
    HANDLE hErr = CreateFileW(wErrName, GENERIC_WRITE, 0, &sa, OPEN_EXISTING, 0, NULL);

    free(wInName);
    free(wOutName);
    free(wErrName);

    if (hIn == INVALID_HANDLE_VALUE || hOut == INVALID_HANDLE_VALUE || hErr == INVALID_HANDLE_VALUE) {
        if (hIn != INVALID_HANDLE_VALUE) {
            CloseHandle(hIn);
        }
        if (hOut != INVALID_HANDLE_VALUE) {
            CloseHandle(hOut);
        }
        if (hErr != INVALID_HANDLE_VALUE) {
            CloseHandle(hErr);
        }
        free(wCwd);
        return 126;
    }

    char* cmdUtf8 = liftBuildCommandLine(argv[5], (const char* const*)(argv + 6), argc - 6);
    wchar_t* wCmd = utf8ToWide(cmdUtf8);
    free(cmdUtf8);

    int exitCode = 126;
    if (wCmd) {
        int runErr = runDirectProcess(wCmd, wCwd, hIn, hOut, hErr, &exitCode);
        if (runErr != 0) {
            const char* msg = "lift: failed to start elevated target process\r\n";
            DWORD written = 0;
            WriteFile(hErr, msg, (DWORD)strlen(msg), &written, NULL);
            exitCode = 126;
        }
        free(wCmd);
    }

    FlushFileBuffers(hOut);
    FlushFileBuffers(hErr);
    CloseHandle(hIn);
    CloseHandle(hOut);
    CloseHandle(hErr);
    free(wCwd);
    return exitCode;
}

typedef struct PipePumpContext {
    HANDLE hSrc;
    HANDLE hDst;
    int closeDstOnEnd;
} PipePumpContext;

static DWORD WINAPI pipePumpThread(LPVOID param) {
    PipePumpContext* ctx = (PipePumpContext*)param;
    char buf[4096];

    for (;;) {
        DWORD bytesRead = 0;
        if (!ReadFile(ctx->hSrc, buf, sizeof(buf), &bytesRead, NULL) || bytesRead == 0) {
            break;
        }
        DWORD totalWritten = 0;
        while (totalWritten < bytesRead) {
            DWORD written = 0;
            if (!WriteFile(ctx->hDst, buf + totalWritten, bytesRead - totalWritten, &written, NULL) || written == 0) {
                goto done;
            }
            totalWritten += written;
        }
    }

done:
    if (ctx->closeDstOnEnd && ctx->hDst != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(ctx->hDst);
        CloseHandle(ctx->hDst);
    }
    return 0;
}

static HANDLE createSessionPipe(const wchar_t* pipeName, DWORD openMode) {
    return CreateNamedPipeW(
        pipeName,
        openMode,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        1,
        65536,
        65536,
        0,
        NULL
    );
}

int liftRun(const LiftOptions* options, int* outExitCode) {
    if (!options || !options->program || options->program[0] == '\0' || !outExitCode) {
        return EINVAL;
    }

    if (liftIsElevated()) {
        char* cmdUtf8 = liftBuildCommandLine(options->program, options->args, options->argCount);
        if (!cmdUtf8) {
            return ENOMEM;
        }
        wchar_t* wCmd = utf8ToWide(cmdUtf8);
        free(cmdUtf8);
        if (!wCmd) {
            return ENOMEM;
        }

        int err = runDirectProcess(
            wCmd,
            NULL,
            GetStdHandle(STD_INPUT_HANDLE),
            GetStdHandle(STD_OUTPUT_HANDLE),
            GetStdHandle(STD_ERROR_HANDLE),
            outExitCode
        );
        free(wCmd);
        return err;
    }

    wchar_t selfPath[MAX_PATH];
    DWORD selfLen = GetModuleFileNameW(NULL, selfPath, MAX_PATH);
    if (selfLen == 0 || selfLen >= MAX_PATH) {
        return EIO;
    }

    char pipeBase[128];
    snprintf(pipeBase, sizeof(pipeBase), "\\\\.\\pipe\\lift_%lu_%llu",
             (unsigned long)GetCurrentProcessId(),
             (unsigned long long)GetTickCount64());

    char inName[256];
    char outName[256];
    char errName[256];
    snprintf(inName, sizeof(inName), "%s_in", pipeBase);
    snprintf(outName, sizeof(outName), "%s_out", pipeBase);
    snprintf(errName, sizeof(errName), "%s_err", pipeBase);

    wchar_t* wInName = utf8ToWide(inName);
    wchar_t* wOutName = utf8ToWide(outName);
    wchar_t* wErrName = utf8ToWide(errName);

    HANDLE hPipeIn = createSessionPipe(wInName, PIPE_ACCESS_OUTBOUND);
    HANDLE hPipeOut = createSessionPipe(wOutName, PIPE_ACCESS_INBOUND);
    HANDLE hPipeErr = createSessionPipe(wErrName, PIPE_ACCESS_INBOUND);

    free(wInName);
    free(wOutName);
    free(wErrName);

    if (hPipeIn == INVALID_HANDLE_VALUE || hPipeOut == INVALID_HANDLE_VALUE || hPipeErr == INVALID_HANDLE_VALUE) {
        if (hPipeIn != INVALID_HANDLE_VALUE) {
            CloseHandle(hPipeIn);
        }
        if (hPipeOut != INVALID_HANDLE_VALUE) {
            CloseHandle(hPipeOut);
        }
        if (hPipeErr != INVALID_HANDLE_VALUE) {
            CloseHandle(hPipeErr);
        }
        return EIO;
    }

    char cwdUtf8[MAX_PATH * 4];
    wchar_t wCwdBuf[MAX_PATH];
    DWORD cwdLen = GetCurrentDirectoryW(MAX_PATH, wCwdBuf);
    if (cwdLen > 0 && cwdLen < MAX_PATH) {
        WideCharToMultiByte(CP_UTF8, 0, wCwdBuf, -1, cwdUtf8, sizeof(cwdUtf8), NULL, NULL);
    } else {
        cwdUtf8[0] = '\0';
    }

    int relayArgCount = options->argCount + 5;
    const char** relayArgs = (const char**)calloc((size_t)relayArgCount, sizeof(char*));
    if (!relayArgs) {
        CloseHandle(hPipeIn);
        CloseHandle(hPipeOut);
        CloseHandle(hPipeErr);
        return ENOMEM;
    }

    relayArgs[0] = "--lift-relay";
    relayArgs[1] = pipeBase;
    relayArgs[2] = cwdUtf8;
    relayArgs[3] = "--";
    relayArgs[4] = options->program;
    for (int i = 0; i < options->argCount; ++i) {
        relayArgs[5 + i] = options->args[i];
    }

    char* relayParamsUtf8 = liftBuildCommandLine("placeholder", relayArgs, relayArgCount);
    free(relayArgs);
    if (!relayParamsUtf8) {
        CloseHandle(hPipeIn);
        CloseHandle(hPipeOut);
        CloseHandle(hPipeErr);
        return ENOMEM;
    }

    const char* paramsStart = relayParamsUtf8 + strlen("placeholder");
    while (*paramsStart == ' ') {
        ++paramsStart;
    }

    wchar_t* wParams = utf8ToWide(paramsStart);
    free(relayParamsUtf8);
    if (!wParams) {
        CloseHandle(hPipeIn);
        CloseHandle(hPipeOut);
        CloseHandle(hPipeErr);
        return ENOMEM;
    }

    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    sei.lpFile = selfPath;
    sei.lpParameters = wParams;
    sei.lpDirectory = (cwdLen > 0 && cwdLen < MAX_PATH) ? wCwdBuf : NULL;
    sei.nShow = 0;

    BOOL launched = ShellExecuteExW(&sei);
    DWORD launchErr = launched ? ERROR_SUCCESS : GetLastError();
    free(wParams);

    if (!launched || !sei.hProcess) {
        CloseHandle(hPipeIn);
        CloseHandle(hPipeOut);
        CloseHandle(hPipeErr);
        return winErrToErrno(launchErr);
    }

    BOOL connIn = ConnectNamedPipe(hPipeIn, NULL) || GetLastError() == ERROR_PIPE_CONNECTED;
    BOOL connOut = ConnectNamedPipe(hPipeOut, NULL) || GetLastError() == ERROR_PIPE_CONNECTED;
    BOOL connErr = ConnectNamedPipe(hPipeErr, NULL) || GetLastError() == ERROR_PIPE_CONNECTED;

    if (!connIn || !connOut || !connErr) {
        TerminateProcess(sei.hProcess, 126);
        CloseHandle(sei.hProcess);
        CloseHandle(hPipeIn);
        CloseHandle(hPipeOut);
        CloseHandle(hPipeErr);
        return EIO;
    }

    PipePumpContext outCtx = {hPipeOut, GetStdHandle(STD_OUTPUT_HANDLE), 0};
    PipePumpContext errCtx = {hPipeErr, GetStdHandle(STD_ERROR_HANDLE), 0};
    PipePumpContext inCtx = {GetStdHandle(STD_INPUT_HANDLE), hPipeIn, 1};

    HANDLE hOutThread = CreateThread(NULL, 0, pipePumpThread, &outCtx, 0, NULL);
    HANDLE hErrThread = CreateThread(NULL, 0, pipePumpThread, &errCtx, 0, NULL);
    HANDLE hInThread = NULL;
    if (inCtx.hSrc != INVALID_HANDLE_VALUE && inCtx.hSrc != NULL) {
        hInThread = CreateThread(NULL, 0, pipePumpThread, &inCtx, 0, NULL);
    }

    WaitForSingleObject(sei.hProcess, INFINITE);

    DWORD procExit = 0;
    GetExitCodeProcess(sei.hProcess, &procExit);
    CloseHandle(sei.hProcess);

    if (hOutThread) {
        WaitForSingleObject(hOutThread, INFINITE);
        CloseHandle(hOutThread);
    }
    if (hErrThread) {
        WaitForSingleObject(hErrThread, INFINITE);
        CloseHandle(hErrThread);
    }
    if (hInThread) {
        CancelSynchronousIo(hInThread);
        WaitForSingleObject(hInThread, 200);
        CloseHandle(hInThread);
    }

    DisconnectNamedPipe(hPipeIn);
    DisconnectNamedPipe(hPipeOut);
    DisconnectNamedPipe(hPipeErr);
    CloseHandle(hPipeIn);
    CloseHandle(hPipeOut);
    CloseHandle(hPipeErr);

    *outExitCode = (int)procExit;
    return 0;
}
