#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <shellapi.h>
#include "config.h"

#ifdef __MINGW32__
int _CRT_glob = 0;
#endif

enum output_mode { OUTPUT_RAW, OUTPUT_PATHS, OUTPUT_WORKTREES };

static BOOL WINAPI ignore_console_ctrl(DWORD event)
{
    return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT;
}

static void report_error(const char *operation)
{
    fprintf(stderr, "cyg-git: %s failed (Windows error %lu)\n", operation, GetLastError());
}

/* Inspect only the Git command; leave the original Unicode arguments untouched. */
static enum output_mode output_mode(int argc, char **argv)
{
    int command = 1;
    while (command < argc && argv[command][0] == '-') {
        const char *arg = argv[command];
        if (!strcmp(arg, "--"))
            break;
        ++command;
        if (!strcmp(arg, "-c") || !strcmp(arg, "-C") ||
            !strcmp(arg, "--git-dir") || !strcmp(arg, "--work-tree") ||
            !strcmp(arg, "--namespace") || !strcmp(arg, "--config-env") ||
            !strcmp(arg, "--attr-source"))
            ++command;
    }
    if (command >= argc)
        return OUTPUT_RAW;
    if (!strcmp(argv[command], "rev-parse")) {
        for (int i = command + 1; i < argc; ++i) {
            if (!strcmp(argv[i], "--"))
                break;
            if (!strcmp(argv[i], "--sq") || !strcmp(argv[i], "--sq-quote") ||
                !strcmp(argv[i], "--parseopt"))
                return OUTPUT_RAW;
        }
        return OUTPUT_PATHS;
    }
    if (!strcmp(argv[command], "worktree") && command + 1 < argc &&
        !strcmp(argv[command + 1], "list")) {
        for (int i = command + 2; i < argc; ++i)
            if (!strcmp(argv[i], "--porcelain"))
                return OUTPUT_WORKTREES;
    }
    return OUTPUT_RAW;
}

static wchar_t *git_executable(void)
{
    DWORD count = GetEnvironmentVariableW(L"CYGWIN_GIT_BIN", NULL, 0);
    if (count > 1) {
        wchar_t *path = malloc((size_t)count * sizeof(*path));
        if (!path)
            return NULL;
        DWORD length = GetEnvironmentVariableW(L"CYGWIN_GIT_BIN", path, count);
        if (!length || length >= count) {
            free(path);
            return NULL;
        }
        return path;
    }
    int length = MultiByteToWideChar(CP_UTF8, 0, DEFAULT_CYGWIN_GIT_BIN, -1, NULL, 0);
    if (!length)
        return NULL;
    wchar_t *path = malloc((size_t)length * sizeof(*path));
    if (path)
        MultiByteToWideChar(CP_UTF8, 0, DEFAULT_CYGWIN_GIT_BIN, -1, path, length);
    return path;
}

static char *cygwin_prefix(void)
{
    char *raw = NULL;
    DWORD count = GetEnvironmentVariableW(L"CYGWIN_PREFIX", NULL, 0);
    if (count > 1) {
        wchar_t *wide = malloc((size_t)count * sizeof(*wide));
        if (!wide)
            return NULL;
        DWORD length = GetEnvironmentVariableW(L"CYGWIN_PREFIX", wide, count);
        if (!length || length >= count) {
            free(wide);
            return NULL;
        }
        int utf8_len = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
        if (!utf8_len) {
            free(wide);
            return NULL;
        }
        raw = malloc((size_t)utf8_len + 1);
        if (raw)
            WideCharToMultiByte(CP_UTF8, 0, wide, -1, raw, utf8_len, NULL, NULL);
        free(wide);
    } else {
        size_t len = strlen(DEFAULT_CYGWIN_PREFIX);
        raw = malloc(len + 2);
        if (raw)
            memcpy(raw, DEFAULT_CYGWIN_PREFIX, len + 1);
    }
    if (!raw)
        return NULL;
    size_t len = strlen(raw);
    if (len && raw[len - 1] != '/') {
        raw[len] = '/';
        raw[len + 1] = '\0';
    }
    return raw;
}

static int is_same_executable(const wchar_t *target_path)
{
    DWORD capacity = MAX_PATH;
    wchar_t *self_path = NULL;
    for (;;) {
        wchar_t *next = realloc(self_path, (size_t)capacity * sizeof(*next));
        if (!next) {
            free(self_path);
            return 0;
        }
        self_path = next;
        DWORD length = GetModuleFileNameW(NULL, self_path, capacity);
        if (!length) {
            free(self_path);
            return 0;
        }
        if (length < capacity)
            break;
        if (capacity > 32768) {
            free(self_path);
            return 0;
        }
        capacity *= 2;
    }

    HANDLE self_file = CreateFileW(self_path, 0,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(self_path);
    if (self_file == INVALID_HANDLE_VALUE)
        return 0;

    HANDLE target_file = CreateFileW(target_path, 0,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (target_file == INVALID_HANDLE_VALUE) {
        CloseHandle(self_file);
        return 0;
    }

    BY_HANDLE_FILE_INFORMATION self_info, target_info;
    int same = GetFileInformationByHandle(self_file, &self_info) &&
               GetFileInformationByHandle(target_file, &target_info) &&
               self_info.dwVolumeSerialNumber == target_info.dwVolumeSerialNumber &&
               self_info.nFileIndexHigh == target_info.nFileIndexHigh &&
               self_info.nFileIndexLow == target_info.nFileIndexLow;
    CloseHandle(target_file);
    CloseHandle(self_file);
    return same;
}

/* Quote Cygwin glob characters, leading '@' response-file syntax, and Windows
 * argument delimiters. Leave plain arguments unquoted: older Cygwin glob
 * parsers truncate long quoted words even when they contain no wildcards. */
static wchar_t *quote_argument(wchar_t *output, const wchar_t *argument)
{
    if (*argument && *argument != L'@' && !wcspbrk(argument, L" \t\r\n\v\"'\\{}[]*?~")) {
        size_t length = wcslen(argument);
        memcpy(output, argument, (length + 1) * sizeof(*output));
        return output + length;
    }
    *output++ = L'"';
    while (*argument) {
        if (*argument == L'\\') {
            size_t slashes = 0;
            while (*argument == L'\\') {
                ++slashes;
                ++argument;
            }
            if (*argument == L'"' || !*argument)
                slashes *= 2;
            while (slashes--)
                *output++ = L'\\';
            if (!*argument)
                break;
        }
        if (*argument == L'"')
            *output++ = L'\\';
        *output++ = *argument++;
    }
    *output++ = L'"';
    *output = L'\0';
    return output;
}

static wchar_t *command_line(const wchar_t *git_path)
{
    int argc;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        return NULL;
    /* The input is Windows' bounded command line; reserve worst-case escaping. */
    size_t capacity = 2 * wcslen(git_path) + 3;
    for (int i = 1; i < argc; ++i)
        capacity += 2 * wcslen(argv[i]) + 3;
    wchar_t *result = malloc(capacity * sizeof(*result));
    if (!result) {
        LocalFree(argv);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    wchar_t *end = quote_argument(result, git_path);
    for (int i = 1; i < argc; ++i) {
        *end++ = L' ';
        end = quote_argument(end, argv[i]);
    }
    LocalFree(argv);
    if ((size_t)(end - result) + 1 > 32767) {
        free(result);
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return NULL;
    }
    return result;
}

static HANDLE inherit_standard_handle(DWORD kind)
{
    HANDLE source = GetStdHandle(kind);
    HANDLE result = NULL;
    if (source && source != INVALID_HANDLE_VALUE) {
        if (!DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(),
                             &result, 0, TRUE, DUPLICATE_SAME_ACCESS))
            return NULL;
        return result;
    }
    SECURITY_ATTRIBUTES security = { sizeof(security), NULL, TRUE };
    result = CreateFileW(L"NUL", kind == STD_INPUT_HANDLE ? GENERIC_READ : GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, NULL);
    return result == INVALID_HANDLE_VALUE ? NULL : result;
}

static int write_bytes(HANDLE output, const char *bytes, size_t length)
{
    if (!output)
        return 1;
    while (length) {
        DWORD amount = length > 65536 ? 65536 : (DWORD)length;
        DWORD written = 0;
        if (!WriteFile(output, bytes, amount, &written, NULL) || !written)
            return 0;
        bytes += written;
        length -= written;
    }
    return 1;
}

static int write_record(HANDLE output, const char *record, size_t length,
                        enum output_mode mode, const char *prefix)
{
    size_t offset = 0;
    if (mode == OUTPUT_WORKTREES) {
        if (length < 9 || memcmp(record, "worktree ", 9))
            return write_bytes(output, record, length);
        offset = 9;
    }
    const char *path = record + offset;
    size_t path_length = length - offset;
    size_t trimmed_length = path_length;
    if (trimmed_length && path[trimmed_length - 1] == '\r')
        --trimmed_length;
    size_t prefix_length = strlen(prefix);
    if (prefix_length && trimmed_length >= prefix_length + 1 &&
        !memcmp(path, prefix, prefix_length) &&
        isalpha((unsigned char)path[prefix_length]) &&
        (trimmed_length == prefix_length + 1 || path[prefix_length + 1] == '/')) {
        const char drive[] = { path[prefix_length], ':', '/' };
        int root = trimmed_length == prefix_length + 1;
        return write_bytes(output, record, offset) &&
               write_bytes(output, drive, root ? 3 : 2) &&
               write_bytes(output, path + prefix_length + 1, path_length - prefix_length - 1);
    }
    return write_bytes(output, record, length);
}

/* Preserve every record, including empty lines, LF, NUL and a final partial line. */
static int forward_paths(HANDLE input, HANDLE output, enum output_mode mode, const char *prefix)
{
    char chunk[8192];
    char *record = NULL;
    size_t length = 0, capacity = 0;
    DWORD count;
    int success = 1;
    for (;;) {
        if (!ReadFile(input, chunk, sizeof(chunk), &count, NULL)) {
            success = GetLastError() == ERROR_BROKEN_PIPE;
            break;
        }
        if (!count)
            break;
        for (DWORD i = 0; i < count; ++i) {
            char byte = chunk[i];
            if (byte == '\n' || byte == '\0') {
                if ((length && !write_record(output, record, length, mode, prefix)) ||
                    !write_bytes(output, &byte, 1)) {
                    success = 0;
                    goto done;
                }
                length = 0;
            } else {
                if (length == capacity) {
                    if (capacity > SIZE_MAX / 2) {
                        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                        success = 0;
                        goto done;
                    }
                    size_t next_capacity = capacity ? capacity * 2 : sizeof(chunk);
                    char *next = realloc(record, next_capacity);
                    if (!next) {
                        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                        success = 0;
                        goto done;
                    }
                    record = next;
                    capacity = next_capacity;
                }
                record[length++] = byte;
            }
        }
    }
    if (success && length)
        success = write_record(output, record, length, mode, prefix);
done:
    free(record);
    return success;
}

int main(int argc, char **argv)
{
    enum output_mode mode = output_mode(argc, argv);
    char *prefix = cygwin_prefix();
    wchar_t *git_path = git_executable();
    if (git_path && is_same_executable(git_path)) {
        fprintf(stderr, "cyg-git: CYGWIN_GIT_BIN must not point to cyg-git itself\n");
        free(git_path);
        free(prefix);
        return 1;
    }
    wchar_t *command = (prefix && git_path) ? command_line(git_path) : NULL;
    if (!command) {
        fprintf(stderr, "cyg-git: cannot prepare Git command\n");
        free(git_path);
        free(prefix);
        return 1;
    }

    STARTUPINFOW startup = {0};
    PROCESS_INFORMATION process = {0};
    SECURITY_ATTRIBUTES security = { sizeof(security), NULL, TRUE };
    HANDLE output_read = NULL;
    int result = 1;
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = inherit_standard_handle(STD_INPUT_HANDLE);
    startup.hStdError = inherit_standard_handle(STD_ERROR_HANDLE);
    if (mode == OUTPUT_RAW) {
        startup.hStdOutput = inherit_standard_handle(STD_OUTPUT_HANDLE);
    } else if (!CreatePipe(&output_read, &startup.hStdOutput, &security, 0) ||
               !SetHandleInformation(output_read, HANDLE_FLAG_INHERIT, 0)) {
        report_error("create output pipe");
        goto cleanup;
    }
    if (!startup.hStdInput || !startup.hStdOutput || !startup.hStdError) {
        report_error("inherit standard handles");
        goto cleanup;
    }
    SetConsoleCtrlHandler(ignore_console_ctrl, TRUE);
    if (!CreateProcessW(git_path, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process)) {
        report_error("start Git");
        goto cleanup;
    }
    CloseHandle(startup.hStdInput);
    CloseHandle(startup.hStdOutput);
    CloseHandle(startup.hStdError);
    startup.hStdInput = startup.hStdOutput = startup.hStdError = NULL;
    int forwarded = 1;
    if (output_read) {
        HANDLE stdout_handle = GetStdHandle(STD_OUTPUT_HANDLE);
        if (stdout_handle == INVALID_HANDLE_VALUE)
            stdout_handle = NULL;
        forwarded = forward_paths(output_read, stdout_handle, mode, prefix);
        if (!forwarded)
            report_error("forward Git output");
        CloseHandle(output_read);
        output_read = NULL;
    }
    DWORD exit_code;
    if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(process.hProcess, &exit_code)) {
        report_error("wait for Git");
    } else if (forwarded) {
        result = (int)exit_code;
    }
cleanup:
    if (process.hThread) CloseHandle(process.hThread);
    if (process.hProcess) CloseHandle(process.hProcess);
    if (startup.hStdInput) CloseHandle(startup.hStdInput);
    if (startup.hStdOutput) CloseHandle(startup.hStdOutput);
    if (startup.hStdError) CloseHandle(startup.hStdError);
    if (output_read) CloseHandle(output_read);
    free(command);
    free(git_path);
    free(prefix);
    return result;
}
