#define _GNU_SOURCE
#include "lift.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <security/pam_appl.h>
#include <signal.h>
#include <syslog.h>

#define LIFT_TS_DIR "/run/lift"
#define LIFT_TS_TIMEOUT_SEC 300

static int readStartTime(pid_t pid, unsigned long long* out) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    char buf[1024];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) {
        return -1;
    }
    buf[n] = '\0';
    char* p = strrchr(buf, ')');
    if (!p) {
        return -1;
    }
    return sscanf(p + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %*u %*u %*d %*d %*d %*d %*d %*d %llu", out) == 1 ? 0 : -1;
}

static int buildTimestampPath(uid_t realUid, char* outPath, size_t outSize) {
    struct stat tty;
    unsigned long long start = 0;
    pid_t sid = getsid(0);
    if (sid < 0 || !isatty(STDIN_FILENO) || fstat(STDIN_FILENO, &tty) != 0 || readStartTime(sid, &start) != 0) {
        return -1;
    }
    int written = snprintf(outPath, outSize, "%s/ts_%u_%d_%llu_%llx", LIFT_TS_DIR, (unsigned int)realUid, (int)sid, start, (unsigned long long)tty.st_rdev);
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

#define LIFT_MAX_PASSWORD 512

typedef struct ConvData {
    int allowPrompt;
} ConvData;

static volatile sig_atomic_t gAbort = 0;
static const int promptSignals[] = {SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGTSTP};

#define PROMPT_SIGNAL_COUNT (sizeof(promptSignals) / sizeof(promptSignals[0]))

static void onSignal(int sig) {
    (void)sig;
    gAbort = 1;
}

static char* readLine(int ttyFd, const char* prompt, int hideInput) {
    char* line = (char*)malloc(LIFT_MAX_PASSWORD + 1);
    if (!line) {
        return NULL;
    }

    struct sigaction sa;
    struct sigaction oldActs[PROMPT_SIGNAL_COUNT];
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < PROMPT_SIGNAL_COUNT; ++i) {
        sigaction(promptSignals[i], &sa, &oldActs[i]);
    }

    struct termios oldTerm;
    struct termios newTerm;
    int hasTermios = hideInput && tcgetattr(ttyFd, &oldTerm) == 0;
    if (hasTermios) {
        newTerm = oldTerm;
        newTerm.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(ttyFd, TCSAFLUSH, &newTerm);
    }

    dprintf(ttyFd, "%s", prompt);

    size_t pos = 0;
    int ok = 0;
    char ch = 0;
    while (!gAbort) {
        ssize_t n = read(ttyFd, &ch, 1);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n != 1) {
            break;
        }
        if (ch == '\n' || ch == '\r') {
            ok = 1;
            break;
        }
        if (pos < LIFT_MAX_PASSWORD) {
            line[pos++] = ch;
        }
    }
    line[pos] = '\0';

    if (hasTermios) {
        tcsetattr(ttyFd, TCSAFLUSH, &oldTerm);
        dprintf(ttyFd, "\n");
    }
    for (size_t i = 0; i < PROMPT_SIGNAL_COUNT; ++i) {
        sigaction(promptSignals[i], &oldActs[i], NULL);
    }

    if (!ok || gAbort) {
        explicit_bzero(line, LIFT_MAX_PASSWORD + 1);
        free(line);
        return NULL;
    }
    return line;
}

static int pamConv(int num, const struct pam_message** msgs, struct pam_response** outResp, void* appData) {
    ConvData* data = (ConvData*)appData;
    struct pam_response* resp = (struct pam_response*)calloc((size_t)num, sizeof(*resp));
    if (!resp) {
        return PAM_BUF_ERR;
    }

    int ttyFd = open("/dev/tty", O_RDWR | O_CLOEXEC | O_NOCTTY);
    int err = ttyFd < 0;
    for (int i = 0; i < num && !err; ++i) {
        const char* text = msgs[i]->msg ? msgs[i]->msg : "";
        switch (msgs[i]->msg_style) {
            case PAM_PROMPT_ECHO_OFF:
            case PAM_PROMPT_ECHO_ON:
                if (!data->allowPrompt) {
                    err = 1;
                    break;
                }
                resp[i].resp = readLine(ttyFd, text, msgs[i]->msg_style == PAM_PROMPT_ECHO_OFF);
                err = resp[i].resp == NULL;
                break;
            case PAM_ERROR_MSG:
            case PAM_TEXT_INFO:
                dprintf(ttyFd, "%s\n", text);
                break;
            default:
                err = 1;
        }
    }
    if (ttyFd >= 0) {
        close(ttyFd);
    }

    if (err) {
        for (int i = 0; i < num; ++i) {
            if (resp[i].resp) {
                explicit_bzero(resp[i].resp, strlen(resp[i].resp));
                free(resp[i].resp);
            }
        }
        free(resp);
        return PAM_CONV_ERR;
    }
    *outResp = resp;
    return PAM_SUCCESS;
}

static int pamCheck(const char* service, const char* userName, int needAuth) {
    char path[128];
    snprintf(path, sizeof(path), "/etc/pam.d/%s", service);
    if (access(path, R_OK) != 0) {
        return EACCES;
    }

    gAbort = 0;
    ConvData data = {needAuth};
    struct pam_conv conv = {pamConv, &data};
    pam_handle_t* pamh = NULL;
    if (pam_start(service, userName, &conv, &pamh) != PAM_SUCCESS) {
        return EACCES;
    }

    int rc = PAM_SUCCESS;
    for (int attempt = 0; needAuth && attempt < 3; ++attempt) {
        rc = pam_authenticate(pamh, PAM_DISALLOW_NULL_AUTHTOK);
        if (rc != PAM_AUTH_ERR) {
            break;
        }
        if (attempt < 2) {
            fputs("Sorry, try again.\n", stderr);
        }
    }
    if (rc == PAM_SUCCESS) {
        rc = pam_acct_mgmt(pamh, PAM_DISALLOW_NULL_AUTHTOK);
    }
    pam_end(pamh, rc);

    if (gAbort) {
        return EINTR;
    }
    return rc == PAM_SUCCESS ? 0 : EACCES;
}

static int authorize(const char* userName, uid_t realUid, int noPrompt) {
    if (noPrompt && pamCheck("lift-noprompt", userName, 0) == 0) {
        return 0;
    }
    int cached = checkSessionCache(realUid);
    int err = pamCheck("lift", userName, !cached);
    if (err == 0) {
        updateSessionCache(realUid);
    }
    return err;
}

#define LIFT_SECURE_PATH "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"

extern char** environ;

static void sanitizeProcess(void) {
    for (int fd = 0; fd < 3; ++fd) {
        if (fcntl(fd, F_GETFD) < 0) {
            open("/dev/null", O_RDWR);
        }
    }
    long maxFd = sysconf(_SC_OPEN_MAX);
    if (maxFd < 0 || maxFd > 65536) {
        maxFd = 65536;
    }
    for (int fd = 3; fd < maxFd; ++fd) {
        close(fd);
    }

    sigset_t set;
    sigemptyset(&set);
    sigprocmask(SIG_SETMASK, &set, NULL);
    for (int sig = 1; sig < NSIG; ++sig) {
        signal(sig, SIG_DFL);
    }
    umask(022);
}

static bool isExecutable(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) && euidaccess(path, X_OK) == 0;
}

static char* resolveProgram(const char* program) {
    if (strchr(program, '/')) {
        return isExecutable(program) ? strdup(program) : NULL;
    }
    const char* pathVar = getenv("PATH");
    char* copy = strdup(pathVar ? pathVar : LIFT_SECURE_PATH);
    if (!copy) {
        return NULL;
    }
    char* result = NULL;
    char* save = NULL;
    for (char* dir = strtok_r(copy, ":", &save); dir && !result; dir = strtok_r(NULL, ":", &save)) {
        if (dir[0] != '/') {
            continue;
        }
        char full[4096];
        int written = snprintf(full, sizeof(full), "%s/%s", dir, program);
        if (written > 0 && (size_t)written < sizeof(full) && isExecutable(full)) {
            result = strdup(full);
        }
    }
    free(copy);
    return result;
}

static bool isKeptEnv(const char* entry) {
    static const char* const keep[] = {"TERM=", "LANG=", "LC_", "DISPLAY=", "COLORTERM="};
    for (size_t i = 0; i < sizeof(keep) / sizeof(keep[0]); ++i) {
        if (strncmp(entry, keep[i], strlen(keep[i])) == 0) {
            return true;
        }
    }
    return false;
}

static char** buildEnv(void) {
    size_t count = 0;
    for (char** e = environ; e && *e; ++e) {
        ++count;
    }
    char** envp = (char**)calloc(count + 5, sizeof(char*));
    if (!envp) {
        return NULL;
    }
    size_t n = 0;
    for (char** e = environ; e && *e; ++e) {
        if (isKeptEnv(*e)) {
            envp[n++] = *e;
        }
    }
    envp[n++] = (char*)"USER=root";
    envp[n++] = (char*)"LOGNAME=root";
    envp[n++] = (char*)"HOME=/root";
    envp[n++] = (char*)"PATH=" LIFT_SECURE_PATH;
    return envp;
}

bool liftIsElevated(void) {
    return geteuid() == 0 ? true : false;
}

int liftRunRelay(int argc, char** argv) {
    (void)argc;
    (void)argv;
    return 1;
}

int liftRun(const LiftOptions* options, int* outExitCode) {
    if (!options || !options->program || options->program[0] == '\0' || !outExitCode || options->argCount < 0 || (options->argCount > 0 && !options->args)) {
        return EINVAL;
    }

    if (geteuid() != 0) {
        return EPERM;
    }

    sanitizeProcess();
    openlog("lift", LOG_PID, LOG_AUTH);

    char userName[256] = "root";
    uid_t realUid = getuid();
    if (realUid != 0) {
        struct passwd* pw = getpwuid(realUid);
        if (!pw || !pw->pw_name) {
            return EACCES;
        }
        snprintf(userName, sizeof(userName), "%s", pw->pw_name);

        int authErr = authorize(userName, realUid, options->noPrompt);
        if (authErr != 0) {
            syslog(LOG_AUTH | LOG_WARNING, "%s : authorization failed ; COMMAND=%s", userName, options->program);
            return authErr;
        }
    }

    char* resolved = resolveProgram(options->program);
    if (!resolved) {
        return ENOENT;
    }

    char** envp = buildEnv();
    char** execArgs = (char**)calloc((size_t)options->argCount + 2, sizeof(char*));
    if (!envp || !execArgs) {
        free(resolved);
        free(envp);
        free(execArgs);
        return ENOMEM;
    }

    execArgs[0] = (char*)options->program;
    for (int i = 0; i < options->argCount; ++i) {
        execArgs[i + 1] = (char*)options->args[i];
    }

    if (setgid(0) != 0 || initgroups("root", 0) != 0 || setuid(0) != 0) {
        int err = errno;
        free(resolved);
        free(envp);
        free(execArgs);
        return err;
    }

    syslog(LOG_AUTH | LOG_NOTICE, "%s : COMMAND=%s", userName, resolved);
    execve(resolved, execArgs, envp);
    int err = errno;
    free(resolved);
    free(envp);
    free(execArgs);
    return err;
}
