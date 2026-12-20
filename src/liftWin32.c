#include "lift.h"
#include "liftInternal.h"

#include <windows.h>
#include <shellapi.h>
#include <sddl.h>
#include <bcrypt.h>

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

bool liftIsElevated(void) {
    BOOL isAdmin = FALSE;
    SID_IDENTIFIER_AUTHORITY ntAuth = SECURITY_NT_AUTHORITY;
    PSID adminGroup = NULL;

    if (AllocateAndInitializeSid(&ntAuth, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                 &adminGroup)) {
        CheckTokenMembership(NULL, adminGroup, &isAdmin);
        FreeSid(adminGroup);
    }
    return isAdmin ? true : false;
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

static bool isAbsoluteUtf8(const char* p) {
    return (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':') || (p[0] == '\\' && p[1] == '\\');
}

int liftRunRelay(int argc, char** argv) {
    if (!liftIsElevated() || argc < 6 || strcmp(argv[4], "--") != 0 || argv[5][0] == '\0' || !isAbsoluteUtf8(argv[5])) {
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

    HANDLE hIn = CreateFileW(wInName, GENERIC_READ, 0, &sa, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    HANDLE hOut = CreateFileW(wOutName, GENERIC_WRITE, 0, &sa, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    HANDLE hErr = CreateFileW(wErrName, GENERIC_WRITE, 0, &sa, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);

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
    int heapOwned;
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
    if (ctx->closeDstOnEnd) {
        CloseHandle(ctx->hDst);
    }
    if (ctx->heapOwned) {
        free(ctx);
    }
    return 0;
}

static HANDLE createSessionPipe(const wchar_t* pipeName, DWORD openMode) {
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    sa.lpSecurityDescriptor = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;BA)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL)) {
        return INVALID_HANDLE_VALUE;
    }
    HANDLE h = CreateNamedPipeW(pipeName, openMode | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, &sa);
    LocalFree(sa.lpSecurityDescriptor);
    return h;
}

static int makePipeBase(char* out, size_t size) {
    unsigned char rnd[16];
    if (BCryptGenRandom(NULL, rnd, sizeof(rnd), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        return -1;
    }
    int pos = snprintf(out, size, "\\\\.\\pipe\\lift_");
    for (int i = 0; i < 16 && pos > 0 && (size_t)pos + 3 < size; ++i) {
        pos += snprintf(out + pos, size - (size_t)pos, "%02x", rnd[i]);
    }
    return 0;
}

typedef struct ConnectCtx {
    HANDLE pipes[3];
} ConnectCtx;

static DWORD WINAPI connectThread(LPVOID param) {
    ConnectCtx* ctx = (ConnectCtx*)param;
    for (int i = 0; i < 3; ++i) {
        if (!ConnectNamedPipe(ctx->pipes[i], NULL) && GetLastError() != ERROR_PIPE_CONNECTED) {
            return 0;
        }
    }
    return 1;
}

static int pipeClientIs(HANDLE pipe, DWORD pid) {
    ULONG clientPid = 0;
    return GetNamedPipeClientProcessId(pipe, &clientPid) && clientPid == pid;
}

static char* wideToUtf8(const wchar_t* wide) {
    int len = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    if (len <= 0) {
        return NULL;
    }
    char* utf8 = (char*)malloc((size_t)len);
    if (!utf8) {
        return NULL;
    }
    if (WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, len, NULL, NULL) <= 0) {
        free(utf8);
        return NULL;
    }
    return utf8;
}

static wchar_t* getSelfPath(void) {
    DWORD cap = 512;
    for (;;) {
        wchar_t* buf = (wchar_t*)malloc(cap * sizeof(wchar_t));
        if (!buf) {
            return NULL;
        }
        DWORD len = GetModuleFileNameW(NULL, buf, cap);
        if (len == 0) {
            free(buf);
            return NULL;
        }
        if (len < cap) {
            return buf;
        }
        free(buf);
        if (cap >= 65536) {
            return NULL;
        }
        cap *= 2;
    }
}

static wchar_t* getCwdAlloc(void) {
    DWORD cap = GetCurrentDirectoryW(0, NULL);
    if (cap == 0) {
        return NULL;
    }
    wchar_t* buf = (wchar_t*)malloc(cap * sizeof(wchar_t));
    if (!buf) {
        return NULL;
    }
    DWORD len = GetCurrentDirectoryW(cap, buf);
    if (len == 0 || len >= cap) {
        free(buf);
        return NULL;
    }
    return buf;
}

static wchar_t* fullPathAlloc(const wchar_t* path) {
    DWORD cap = GetFullPathNameW(path, 0, NULL, NULL);
    if (cap == 0) {
        return NULL;
    }
    wchar_t* buf = (wchar_t*)malloc((cap + 5) * sizeof(wchar_t));
    if (!buf) {
        return NULL;
    }
    DWORD len = GetFullPathNameW(path, cap, buf, NULL);
    if (len == 0 || len >= cap) {
        free(buf);
        return NULL;
    }
    return buf;
}

static bool isFile(const wchar_t* path) {
    DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static wchar_t* searchPathAlloc(const wchar_t* dirs, const wchar_t* file) {
    DWORD cap = SearchPathW(dirs, file, L".exe", 0, NULL, NULL);
    if (cap == 0) {
        return NULL;
    }
    wchar_t* buf = (wchar_t*)malloc(cap * sizeof(wchar_t));
    if (!buf) {
        return NULL;
    }
    DWORD len = SearchPathW(dirs, file, L".exe", cap, buf, NULL);
    if (len == 0 || len >= cap) {
        free(buf);
        return NULL;
    }
    return buf;
}

static int resolveProgram(const char* program, char** outUtf8) {
    wchar_t* wProg = utf8ToWide(program);
    if (!wProg) {
        return ENOMEM;
    }

    wchar_t* found = NULL;
    if (wcspbrk(wProg, L"\\/:")) {
        wchar_t* full = fullPathAlloc(wProg);
        if (full && !isFile(full)) {
            wcscat(full, L".exe");
            if (!isFile(full)) {
                free(full);
                full = NULL;
            }
        }
        found = full;
    } else {
        DWORD pathLen = GetEnvironmentVariableW(L"PATH", NULL, 0);
        wchar_t* pathVar = pathLen ? (wchar_t*)malloc(pathLen * sizeof(wchar_t)) : NULL;
        if (pathVar && GetEnvironmentVariableW(L"PATH", pathVar, pathLen) == pathLen - 1) {
            found = searchPathAlloc(pathVar, wProg);
        }
        free(pathVar);
    }
    free(wProg);

    if (!found) {
        return ENOENT;
    }
    const wchar_t* ext = wcsrchr(found, L'.');
    if (!ext || (_wcsicmp(ext, L".exe") != 0 && _wcsicmp(ext, L".com") != 0)) {
        free(found);
        return EINVAL;
    }
    *outUtf8 = wideToUtf8(found);
    free(found);
    return *outUtf8 ? 0 : ENOMEM;
}

static int launchRelay(const LiftOptions* options, const char* pipeBase, SHELLEXECUTEINFOW* sei) {
    int err = ENOMEM;
    char* resolved = NULL;
    int relayArgCount = options->argCount + 5;
    const char** relayArgs = NULL;
    char* relayParams = NULL;
    wchar_t* wParams = NULL;
    wchar_t* wCwd = getCwdAlloc();
    char* cwdUtf8 = wCwd ? wideToUtf8(wCwd) : NULL;
    wchar_t* selfPath = getSelfPath();

    err = resolveProgram(options->program, &resolved);
    if (err != 0) {
        goto done;
    }
    err = ENOMEM;
    relayArgs = (const char**)calloc((size_t)relayArgCount, sizeof(char*));
    if (!selfPath || !relayArgs) {
        goto done;
    }

    relayArgs[0] = "--lift-relay";
    relayArgs[1] = pipeBase;
    relayArgs[2] = cwdUtf8 ? cwdUtf8 : "";
    relayArgs[3] = "--";
    relayArgs[4] = resolved;
    for (int i = 0; i < options->argCount; ++i) {
        relayArgs[5 + i] = options->args[i];
    }

    relayParams = liftBuildCommandLine("placeholder", relayArgs, relayArgCount);
    if (!relayParams) {
        goto done;
    }
    const char* paramsStart = relayParams + strlen("placeholder");
    while (*paramsStart == ' ') {
        ++paramsStart;
    }
    wParams = utf8ToWide(paramsStart);
    if (!wParams) {
        goto done;
    }

    ZeroMemory(sei, sizeof(*sei));
    sei->cbSize = sizeof(*sei);
    sei->fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei->lpVerb = L"runas";
    sei->lpFile = selfPath;
    sei->lpParameters = wParams;
    sei->lpDirectory = wCwd;
    sei->nShow = 0;

    BOOL launched = ShellExecuteExW(sei);
    DWORD launchErr = GetLastError();
    if (!launched) {
        err = winErrToErrno(launchErr);
    } else if (!sei->hProcess) {
        err = EIO;
    } else {
        err = 0;
    }

done:
    free(resolved);
    free(relayArgs);
    free(relayParams);
    free(wParams);
    free(cwdUtf8);
    free(wCwd);
    free(selfPath);
    return err;
}

int liftRun(const LiftOptions* options, int* outExitCode) {
    if (!options || !options->program || options->program[0] == '\0' || !outExitCode || options->argCount < 0 || (options->argCount > 0 && !options->args)) {
        return EINVAL;
    }

    if (liftIsElevated()) {
        char* resolved = NULL;
        int resErr = resolveProgram(options->program, &resolved);
        if (resErr != 0) {
            return resErr;
        }
        char* cmdUtf8 = liftBuildCommandLine(resolved, options->args, options->argCount);
        free(resolved);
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

    char pipeBase[128];
    if (makePipeBase(pipeBase, sizeof(pipeBase)) != 0) {
        return EIO;
    }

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

    SHELLEXECUTEINFOW sei;
    int launchErr = launchRelay(options, pipeBase, &sei);
    if (launchErr != 0) {
        CloseHandle(hPipeIn);
        CloseHandle(hPipeOut);
        CloseHandle(hPipeErr);
        return launchErr;
    }

    ConnectCtx cc = {{hPipeIn, hPipeOut, hPipeErr}};
    DWORD connOk = 0;
    HANDLE hConn = CreateThread(NULL, 0, connectThread, &cc, 0, NULL);
    if (hConn) {
        HANDLE waitList[2] = {hConn, sei.hProcess};
        if (WaitForMultipleObjects(2, waitList, FALSE, INFINITE) != WAIT_OBJECT_0) {
            while (WaitForSingleObject(hConn, 20) == WAIT_TIMEOUT) {
                CancelSynchronousIo(hConn);
            }
        }
        GetExitCodeThread(hConn, &connOk);
        CloseHandle(hConn);
    }

    DWORD relayPid = GetProcessId(sei.hProcess);
    if (!connOk || !pipeClientIs(hPipeIn, relayPid) || !pipeClientIs(hPipeOut, relayPid) || !pipeClientIs(hPipeErr, relayPid)) {
        TerminateProcess(sei.hProcess, 126);
        CloseHandle(sei.hProcess);
        CloseHandle(hPipeIn);
        CloseHandle(hPipeOut);
        CloseHandle(hPipeErr);
        return EIO;
    }

    PipePumpContext outCtx = {hPipeOut, GetStdHandle(STD_OUTPUT_HANDLE), 0, 0};
    PipePumpContext errCtx = {hPipeErr, GetStdHandle(STD_ERROR_HANDLE), 0, 0};

    HANDLE hOutThread = CreateThread(NULL, 0, pipePumpThread, &outCtx, 0, NULL);
    HANDLE hErrThread = CreateThread(NULL, 0, pipePumpThread, &errCtx, 0, NULL);
    HANDLE hInThread = NULL;
    HANDLE hStdIn = GetStdHandle(STD_INPUT_HANDLE);
    if (hStdIn != INVALID_HANDLE_VALUE && hStdIn != NULL) {
        PipePumpContext* inCtx = (PipePumpContext*)malloc(sizeof(*inCtx));
        if (inCtx) {
            inCtx->hSrc = hStdIn;
            inCtx->hDst = hPipeIn;
            inCtx->closeDstOnEnd = 1;
            inCtx->heapOwned = 1;
            hInThread = CreateThread(NULL, 0, pipePumpThread, inCtx, 0, NULL);
            if (hInThread) {
                hPipeIn = INVALID_HANDLE_VALUE;
            } else {
                free(inCtx);
            }
        }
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
        for (int i = 0; i < 20 && WaitForSingleObject(hInThread, 25) == WAIT_TIMEOUT; ++i) {
            CancelSynchronousIo(hInThread);
        }
        CloseHandle(hInThread);
    }

    if (hPipeIn != INVALID_HANDLE_VALUE) {
        DisconnectNamedPipe(hPipeIn);
        CloseHandle(hPipeIn);
    }
    DisconnectNamedPipe(hPipeOut);
    DisconnectNamedPipe(hPipeErr);
    CloseHandle(hPipeOut);
    CloseHandle(hPipeErr);

    *outExitCode = (int)procExit;
    return 0;
}
