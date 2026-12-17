#define _GNU_SOURCE
#include "lift.h"

#include <crypt.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <shadow.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define LIFT_TS_DIR "/run/lift"
#define LIFT_TS_TIMEOUT_SEC 300

static void secureZero(void* ptr, size_t len) {
    volatile unsigned char* p = (volatile unsigned char*)ptr;
    while (len--) {
        *p++ = 0;
    }
}

static int buildTimestampPath(uid_t realUid, char* outPath, size_t outSize) {
    pid_t sid = getsid(0);
    if (sid < 0) {
        return -1;
    }
    int written = snprintf(outPath, outSize, "%s/ts_%u_%d", LIFT_TS_DIR, (unsigned int)realUid, (int)sid);
    return (written > 0 && (size_t)written < outSize) ? 0 : -1;
}

static int ensureTimestampDir(void) {
    struct stat st;
    if (lstat(LIFT_TS_DIR, &st) == 0) {
        if (!S_ISDIR(st.st_mode) || st.st_uid != 0) {
            return -1;
        }
        chmod(LIFT_TS_DIR, 0700);
        return 0;
    }
    if (mkdir(LIFT_TS_DIR, 0700) != 0) {
        return -1;
    }
    if (chown(LIFT_TS_DIR, 0, 0) != 0) {
        return -1;
    }
    return 0;
}

static int checkSessionCache(uid_t realUid) {
    char path[128];
    if (buildTimestampPath(realUid, path, sizeof(path)) != 0) {
        return 0;
    }

    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return 0;
    }

    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != 0 || (st.st_mode & 0777) != 0600) {
        close(fd);
        return 0;
    }

    time_t savedSec = 0;
    ssize_t bytesRead = read(fd, &savedSec, sizeof(savedSec));
    close(fd);

    if (bytesRead != (ssize_t)sizeof(savedSec)) {
        return 0;
    }

    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0;
    }

    if (now.tv_sec >= savedSec && (now.tv_sec - savedSec) <= LIFT_TS_TIMEOUT_SEC) {
        return 1;
    }

    return 0;
}

static void updateSessionCache(uid_t realUid) {
    if (ensureTimestampDir() != 0) {
        return;
    }

    char path[128];
    if (buildTimestampPath(realUid, path, sizeof(path)) != 0) {
        return;
    }

    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return;
    }

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return;
    }

    if (fchown(fd, 0, 0) == 0) {
        time_t sec = now.tv_sec;
        ssize_t ignored = write(fd, &sec, sizeof(sec));
        (void)ignored;
    }
    close(fd);
}

static int verifyUserPassword(const char* userName) {
    struct spwd* sp = getspnam(userName);
    if (!sp || !sp->sp_pwdp || sp->sp_pwdp[0] == '\0' || sp->sp_pwdp[0] == '!' || sp->sp_pwdp[0] == '*') {
        return EACCES;
    }

    int ttyFd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (ttyFd < 0) {
        return ENOTTY;
    }

    struct termios oldTerm;
    struct termios newTerm;
    int hasTermios = (tcgetattr(ttyFd, &oldTerm) == 0);
    if (hasTermios) {
        newTerm = oldTerm;
        newTerm.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(ttyFd, TCSANOW, &newTerm);
    }

    int authenticated = 0;
    char prompt[256];
    snprintf(prompt, sizeof(prompt), "[lift] password for %s: ", userName);

    for (int attempt = 0; attempt < 3; ++attempt) {
        ssize_t ignored = write(ttyFd, prompt, strlen(prompt));
        (void)ignored;

        char passBuf[256];
        size_t pos = 0;
        char ch = 0;
        while (pos + 1 < sizeof(passBuf) && read(ttyFd, &ch, 1) == 1) {
            if (ch == '\n' || ch == '\r') {
                break;
            }
            passBuf[pos++] = ch;
        }
        passBuf[pos] = '\0';

        ignored = write(ttyFd, "\n", 1);
        (void)ignored;

        char* hashed = crypt(passBuf, sp->sp_pwdp);
        secureZero(passBuf, sizeof(passBuf));

        if (hashed && strcmp(hashed, sp->sp_pwdp) == 0) {
            authenticated = 1;
            break;
        }

        if (attempt < 2) {
            const char* retryMsg = "Sorry, try again.\n";
            ignored = write(ttyFd, retryMsg, strlen(retryMsg));
            (void)ignored;
        }
    }

    if (hasTermios) {
        tcsetattr(ttyFd, TCSANOW, &oldTerm);
    }
    close(ttyFd);

    return authenticated ? 0 : EACCES;
}

int liftIsElevated(void) {
    return geteuid() == 0 ? 1 : 0;
}

int liftRunRelay(int argc, char** argv) {
    (void)argc;
    (void)argv;
    return 1;
}

int liftRun(const LiftOptions* options, int* outExitCode) {
    if (!options || !options->program || options->program[0] == '\0' || !outExitCode) {
        return EINVAL;
    }

    if (geteuid() != 0) {
        return EPERM;
    }

    uid_t realUid = getuid();
    if (realUid != 0) {
        if (!checkSessionCache(realUid)) {
            struct passwd* pw = getpwuid(realUid);
            if (!pw || !pw->pw_name) {
                return EACCES;
            }
            int authErr = verifyUserPassword(pw->pw_name);
            if (authErr != 0) {
                return authErr;
            }
        }
        updateSessionCache(realUid);
    }

    if (setgid(0) != 0) {
        return errno;
    }
    if (initgroups("root", 0) != 0) {
        return errno;
    }
    if (setuid(0) != 0) {
        return errno;
    }

    setenv("USER", "root", 1);
    setenv("LOGNAME", "root", 1);
    setenv("HOME", "/root", 1);

    char** execArgs = (char**)calloc((size_t)options->argCount + 2, sizeof(char*));
    if (!execArgs) {
        return ENOMEM;
    }

    execArgs[0] = (char*)options->program;
    for (int i = 0; i < options->argCount; ++i) {
        execArgs[i + 1] = (char*)options->args[i];
    }

    execvp(options->program, execArgs);
    int err = errno;
    free(execArgs);
    return err;
}
