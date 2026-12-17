# lift

A lightweight, cross-platform privilege elevation utility and C library for **Linux** and **Windows** by **REX-ME**.

`lift` executes commands with elevated privileges (`root` on Linux, Administrator via UAC on Windows) without external wrappers like `sudo`, `doas`, or `pkexec`, while keeping standard I/O (`stdin`, `stdout`, `stderr`) and exit codes attached to the calling terminal.

## Features

- **Zero external wrappers:** Uses native `setuid(0)` + `/etc/shadow` (`crypt`) authentication on Linux and native UAC (`ShellExecuteExW` with `"runas"`) on Windows.
- **In-terminal I/O redirection:** Streams `stdin`, `stdout`, and `stderr` over session-scoped named pipes on Windows so elevated commands return output and exit codes directly to the invoking shell.
- **Session timestamp cache (Linux):** Caches authentication per session (`CLOCK_MONOTONIC`) for 5 minutes under `/run/lift`.
- **Reusable shared library:** Exposes `liftIsElevated`, `liftRun`, and `liftRunRelay` via `liblift` (`lift::lib`).

## Requirements

- C17 compiler (GCC, Clang, or MSVC)
- CMake 3.31 or newer
- [RCM (REX-ME CMake Helpers)](https://github.com) (`Target`, `CompilerOptions`, `BuildConfig`)
- `libcrypt` (`-lcrypt`) on Linux

## Build & Test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

### Linux Setuid Installation

On Linux, the `lift` binary requires `root` ownership and the `setuid` bit (`4755`) on a POSIX filesystem supporting `suid`:

```bash
cmake --install build --prefix /usr/local
sudo ldconfig
sudo chown root:root /usr/local/bin/lift
sudo chmod 4755 /usr/local/bin/lift
```

## Usage

```bash
lift <command> [args...]
lift --version
lift --info
lift --help
```

### Examples

```bash
# Linux
lift apt update && lift apt upgrade

# Windows
lift whoami /groups
```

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

## License

Licensed under the Apache License, Version 2.0. See [LICENSE.md](LICENSE.md) for details.