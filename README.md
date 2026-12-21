# Cyg-Git

Use Cygwin Git from Windows applications such as VS Code and GitLens.

Cyg-Git is a small native Windows `git.exe` proxy. It starts the real Cygwin Git,
converts supported repository-path output to Windows paths, and preserves Git's
arguments, input, output and exit status. You can keep your existing Cygwin Git
installation and configuration.

## Why this exists

Cygwin Git can return a repository path such as:

```text
/cygdrive/e/project/example
```

A Windows application may then try to use that path as its working directory and
fail with `ENOENT`, even though Git itself is installed. For supported queries,
Cyg-Git returns the Windows equivalent:

```text
e:/project/example
```

The proxy also protects arguments such as `stash@{0}` and wildcard pathspecs from
Cygwin's argument expansion when Git is launched by a native Windows application.

## Features

- Direct process creation with `CreateProcessW`, without an intermediate `cmd.exe`.
- Unicode argument handling, including spaces, quotes, braces and backslashes.
- Complete multi-line `rev-parse` output, including Git directory, common directory
  and superproject fields used by editors and submodules.
- Path conversion for `worktree list --porcelain`, including its NUL-delimited mode.
- Binary-safe passthrough for ordinary commands, standard input and standard error.
- Original Git exit codes and LF/NUL output separators.

## Get a Windows build

Download `cyg-git-<version>-windows-x64.zip` from this repository's **Releases**
page, or open the **Actions** tab, select a successful **Build Windows** run, and
download **cyg-git-windows-x64** from its **Artifacts** section.

The archive contains:

| File | Purpose |
| --- | --- |
| `git.exe` | Native Windows x64 proxy |
| `SHA256SUMS.txt` | SHA256 checksum of `git.exe` |
| `README.md` | Build and usage instructions |
| `LICENSE` | MIT license |

The workflow runs on `v*` version tag pushes and manual dispatch. It builds
Release with MSVC and the static MSVC runtime, runs the test suite, and retains
artifacts for 30 days. Pushing a version tag matching `v*` (for example `v1.0.0`
or `v1.0.0-rc.1`) automatically publishes a GitHub Release with the zipped
archive and its `SHA256SUMS.txt` (tags containing `-` are marked as
pre-releases).

The destination machine still needs Cygwin Git. The archive does not bundle Git
or the Cygwin runtime.

## Use with VS Code and GitLens

1. Keep the real Cygwin Git installed, normally at `C:\cygwin64\bin\git.exe`.
2. Put the proxy in a separate directory. Do not overwrite the real Git executable.
3. Let VS Code discover the proxy through your existing executable search path.
   If you changed the Windows `PATH`, restart VS Code so it inherits the change.
4. Reload the window after replacing an existing proxy, so the Git extensions
   rediscover repositories.

For example, an installation at `C:\cygwin64\usr\local\bin\git.exe` can be
found when that directory precedes other Git installations in the Windows `PATH`.
An explicit VS Code `git.path` setting, if already configured, takes precedence;
check the Git output panel to see which executable the editor selected.

From a repository, check the proxy directly in PowerShell:

```powershell
& C:/cygwin64/usr/local/bin/git.exe --version
& C:/cygwin64/usr/local/bin/git.exe rev-parse --show-toplevel --git-dir --git-common-dir --show-superproject-working-tree
& C:/cygwin64/usr/local/bin/git.exe stash show 'stash@{0}' --name-status -u
```

The last command requires an existing stash. Cygwin shell users can continue to
call `/usr/bin/git` directly; the proxy is intended for native Windows callers.

## Configuration

| Setting | Default | Purpose |
| --- | --- | --- |
| `CYGWIN_GIT_BIN` | `C:/cygwin64/bin/git.exe` | Path to the real Cygwin Git executable |
| `CYGWIN_PREFIX` | `/cygdrive/` | Cygwin drive-mount prefix used in path conversion |

Both settings accept CMake `-D` values at build time and environment-variable
overrides at runtime. The runtime environment takes precedence. The drive prefix
should include its trailing slash.

`CYGWIN_GIT_BIN` must point to the real Git executable, never this proxy.

## Build from source

Requirements:

- CMake 3.30 or newer.
- A native Windows compiler: MinGW-w64 or MSVC.
- Ninja when using the Ninja generator.

Cygwin's own `gcc` is not supported for building the proxy. Cygwin Git is needed
at runtime, but is not needed to compile it.

### MinGW-w64

Adjust the compiler path to your installation:

```powershell
cmake -S . -B build/native-debug -G Ninja `
  -DCMAKE_C_COMPILER=D:/mingw64/bin/gcc.exe `
  -DCMAKE_BUILD_TYPE=Debug
cmake --build build/native-debug --parallel 2
```

Output: `build/native-debug/git.exe`.

### MSVC

The following matches the GitHub Actions build:

```powershell
cmake -S . -B build/ci -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_C_STANDARD=11 `
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build build/ci --config Release --parallel 2
```

Output: `build/ci/Release/git.exe`.

Use separate build directories for different compilers to avoid reusing an
incompatible CMake cache.

## Compatibility and troubleshooting

- **`ENOENT` with a `/cygdrive/...` working directory:** check whether the extension
  is using the proxy rather than the real Cygwin executable.
- **`stash@0 is not a valid reference`:** use a build containing the argument-quoting
  fix, then retry. The braces in `stash@{0}` must reach Git unchanged.
- **`refname 'stash' is ambiguous`:** a branch or tag named `stash` can conflict with
  the stash reference. Use `refs/stash@{0}` to identify the stash explicitly, or
  rename the conflicting branch/tag if appropriate.

This is a targeted path-compatibility proxy, not a replacement for every Git for
Windows behavior. Custom mounts outside `CYGWIN_PREFIX` and arbitrary POSIX paths
printed by other Git commands are not converted. Shell-quoted `rev-parse --sq`,
`--sq-quote` and `--parseopt` output is passed through unchanged.

Argument quoting targets Cygwin's default glob mode. Custom `CYGWIN=noglob`
settings use different quoting rules, and older Cygwin versions can truncate very
long quoted arguments; those runtime limitations are not removed by the proxy.
