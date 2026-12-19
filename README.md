# lift

Privilege elevation for Linux and Windows, as a small CLI and a C library.

`lift <command>` runs a command as root (Linux) or as administrator (Windows) and keeps stdin, stdout, stderr and the exit code attached to the calling terminal. It does not depend on sudo, doas or pkexec.

## How it works

- **Linux:** `lift` is a setuid-root binary. Authorization goes through PAM (service `lift`). After that it resets the environment and executes the program as root.
- **Windows:** `lift` restarts itself through UAC (`runas`). The elevated instance starts the target and connects back to the calling process over three named pipes (stdin, stdout, stderr). The pipes get a random name and are restricted to administrators.

## Requirements

- C17 compiler, CMake 3.31 or newer
- [RCM](https://github.com/CHANGE-ME) (`Target`, `CompilerOptions`, `BuildConfig`)
- Linux: PAM development files (`libpam0g-dev` on Debian/Ubuntu, `pam-devel` on Fedora)

## Build

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## Install

There is no installer.

### Windows

```
cmake --install build --config Release --prefix "C:\Program Files\lift"
```

Add `C:\Program Files\lift\bin` to `PATH`. Alternatively copy `lift.exe` (and `lift.dll`, if built shared) to any directory in `PATH`. No further setup is needed, UAC is the authorization.

### Linux

1. Install the binary and library:

   ```
   sudo cmake --install build --prefix /usr/local
   sudo ldconfig
   ```

2. Make the binary setuid root:

   ```
   sudo chown root:root /usr/local/bin/lift
   sudo chmod 4755 /usr/local/bin/lift
   ```

   The file system must allow setuid (no `nosuid` mount). The library code runs as root, so `liblift` must be owned by root and not writable by others.

3. Create the PAM service `/etc/pam.d/lift`. Without this file lift refuses to run. Example for Debian/Ubuntu, only members of group `sudo` may elevate:

   ```
   auth    required pam_wheel.so use_uid group=sudo
   @include common-auth
   @include common-account
   ```

   On Fedora/RHEL/Arch use `auth include system-auth` and `account include system-auth` instead of the `@include` lines, and group `wheel`.

4. Optional, for `--no-prompt`: create `/etc/pam.d/lift-noprompt`. If its account check succeeds, the password prompt is skipped. Example, only members of group `lift-nopasswd`:

   ```
   account required pam_succeed_if.so user ingroup lift-nopasswd
   ```

   Without this file `--no-prompt` has no effect and the normal prompt appears.

5. Check:

   ```
   lift id
   ```

On WSL2 this works inside the Linux file system (not under `/mnt/c`).

## Usage

```
lift [-n|--no-prompt|/n|/noPrompt] <command> [args...]
lift --version | -v | /version
lift --info | /info
lift --help | -h | /help
```

The options are only recognized directly after `lift`. Everything from the command name on is passed to the command unchanged.

```
# Linux
lift apt update

# Windows
lift whoami /groups
```

The command is looked up in the caller's `PATH` and must be an executable. On Windows, batch files go through the interpreter: `lift cmd.exe /c script.bat`.

## Behavior

- **Environment (Linux):** The target gets a clean environment. Kept: `TERM`, `LANG`, `LC_*`, `DISPLAY`, `COLORTERM`. Set: `USER`, `LOGNAME`, `HOME`, and a fixed `PATH`.
- **Session cache (Linux):** After a successful authentication the password is not asked again for 5 minutes. The cache is bound to the user, the session and the terminal, and lives in `/run/lift`.
- **Logging (Linux):** Successful and failed attempts go to syslog (`LOG_AUTH`).
- **`--no-prompt` (Windows):** Ignored. The prompt is UAC and cannot be suppressed by a program. If the shell is already elevated, there is no prompt anyway.
- **Exit codes:** The exit code of the command. `126` if lift itself failed to start it.

## Library API

```c
#include <lift.h>

int main(void) {
    const char* args[] = {"/groups"};
    LiftOptions opts = {
        .program = "whoami",
        .args = args,
        .argCount = 1,
        .noPrompt = 0
    };

    int exitCode = 0;
    int err = liftRun(&opts, &exitCode);
    return (err == 0) ? exitCode : 1;
}
```

- `liftRun` returns 0 or an `errno` value. On Linux it replaces the process on success and only returns on error.
- `liftIsElevated` returns 1 if the process has root/administrator rights.
- `liftRunRelay` is internal to the Windows elevation and is only called by the `lift` executable.

## Security notes

lift has not been audited. On Linux it is a setuid binary: install it only from a build you trust and keep `/etc/pam.d/lift` restrictive.

## License

Apache License 2.0, see [LICENSE.md](LICENSE.md).