#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static int g_failures = 0;

struct run_result {
    DWORD exit_code;
    char *out;
    size_t out_len;
    char *err;
    size_t err_len;
};

static void free_result(struct run_result *r)
{
    free(r->out);
    free(r->err);
    r->out = r->err = NULL;
    r->out_len = r->err_len = 0;
}

static char *read_all_pipe(HANDLE h, size_t *out_len)
{
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf)
        return NULL;
    DWORD n = 0;
    while (ReadFile(h, buf + len, (DWORD)(cap - len - 1), &n, NULL) && n > 0) {
        len += n;
        if (len + 1 >= cap) {
            cap *= 2;
            char *next = realloc(buf, cap);
            if (!next) {
                free(buf);
                return NULL;
            }
            buf = next;
        }
    }
    buf[len] = '\0';
    *out_len = len;
    return buf;
}

static void set_hex_env(const char *name, const char *data, size_t len)
{
    static const char hex[] = "0123456789abcdef";
    char *encoded = malloc(len * 2 + 1);
    if (!encoded)
        return;
    for (size_t i = 0; i < len; ++i) {
        unsigned char b = (unsigned char)data[i];
        encoded[i * 2] = hex[b >> 4];
        encoded[i * 2 + 1] = hex[b & 0x0f];
    }
    encoded[len * 2] = '\0';
    SetEnvironmentVariableA(name, encoded);
    free(encoded);
}

static int run_proxy(const char *proxy_exe, const char *args,
                     const char *stdin_data, size_t stdin_len,
                     int null_stdout, struct run_result *res)
{
    memset(res, 0, sizeof(*res));
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE in_r = NULL, in_w = NULL;
    HANDLE out_r = NULL, out_w = NULL;
    HANDLE err_r = NULL, err_w = NULL;

    if (!CreatePipe(&in_r, &in_w, &sa, 0) ||
        !SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0))
        return 0;
    if (!null_stdout) {
        if (!CreatePipe(&out_r, &out_w, &sa, 0) ||
            !SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0))
            return 0;
    }
    if (!CreatePipe(&err_r, &err_w, &sa, 0) ||
        !SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0))
        return 0;

    size_t cmd_len = strlen(proxy_exe) + strlen(args) + 4;
    char *cmd = malloc(cmd_len);
    snprintf(cmd, cmd_len, "\"%s\" %s", proxy_exe, args);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_r;
    si.hStdOutput = null_stdout ? NULL : out_w;
    si.hStdError = err_w;

    BOOL ok = CreateProcessA(proxy_exe, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    free(cmd);
    CloseHandle(in_r);
    if (out_w) CloseHandle(out_w);
    CloseHandle(err_w);
    if (!ok) {
        CloseHandle(in_w);
        if (out_r) CloseHandle(out_r);
        CloseHandle(err_r);
        return 0;
    }

    if (stdin_data && stdin_len) {
        DWORD written = 0;
        WriteFile(in_w, stdin_data, (DWORD)stdin_len, &written, NULL);
    }
    CloseHandle(in_w);

    if (out_r) {
        res->out = read_all_pipe(out_r, &res->out_len);
        CloseHandle(out_r);
    }
    res->err = read_all_pipe(err_r, &res->err_len);
    CloseHandle(err_r);

    WaitForSingleObject(pi.hProcess, 10000);
    GetExitCodeProcess(pi.hProcess, &res->exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}

static void check_bytes(const char *name, const char *actual, size_t actual_len,
                        const char *expected, size_t expected_len)
{
    if (actual_len != expected_len || (expected_len && memcmp(actual, expected, expected_len) != 0)) {
        fprintf(stderr, "FAIL [%s]:\n  expected (%zu bytes): [%.*s]\n  actual   (%zu bytes): [%.*s]\n",
                name, expected_len, (int)expected_len, expected,
                actual_len, (int)actual_len, actual ? actual : "(null)");
        ++g_failures;
    }
}

static void check_exit(const char *name, DWORD actual, DWORD expected)
{
    if (actual != expected) {
        fprintf(stderr, "FAIL [%s]: expected exit %lu, got %lu\n",
                name, (unsigned long)expected, (unsigned long)actual);
        ++g_failures;
    }
}

static void reset_env(const char *mock_exe)
{
    SetEnvironmentVariableA("CYGWIN_GIT_BIN", mock_exe);
    SetEnvironmentVariableA("CYGWIN_PREFIX", NULL);
    SetEnvironmentVariableA("MOCK_MODE", "stdout_hex");
    SetEnvironmentVariableA("MOCK_STDOUT_HEX", NULL);
    SetEnvironmentVariableA("MOCK_STDERR", NULL);
    SetEnvironmentVariableA("MOCK_EXIT", NULL);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <git.exe> <mock_git.exe>\n", argv[0]);
        return 2;
    }
    const char *proxy = argv[1];
    const char *mock = argv[2];
    struct run_result r;

    /* 1. rev-parse multi-line LF paths, root drive, empty line, partial last line */
    reset_env(mock);
    {
        const char input[] = "/cygdrive/e/project/repo\n/cygdrive/c\n.git\n\n/cygdrive/efoo\n/cygdrive/d/sub";
        const char expect[] = "e:/project/repo\nc:/\n.git\n\n/cygdrive/efoo\nd:/sub";
        set_hex_env("MOCK_STDOUT_HEX", input, sizeof(input) - 1);
        run_proxy(proxy, "rev-parse --show-toplevel --git-dir", NULL, 0, 0, &r);
        check_exit("rev-parse-lf", r.exit_code, 0);
        check_bytes("rev-parse-lf", r.out, r.out_len, expect, sizeof(expect) - 1);
        free_result(&r);
    }

    /* 2. rev-parse NUL-delimited */
    reset_env(mock);
    {
        const char input[] = "/cygdrive/e/a\0/cygdrive/c\0";
        const char expect[] = "e:/a\0c:/\0";
        set_hex_env("MOCK_STDOUT_HEX", input, sizeof(input) - 1);
        run_proxy(proxy, "rev-parse --show-toplevel", NULL, 0, 0, &r);
        check_exit("rev-parse-nul", r.exit_code, 0);
        check_bytes("rev-parse-nul", r.out, r.out_len, expect, sizeof(expect) - 1);
        free_result(&r);
    }

    /* 3. rev-parse CRLF including root drive */
    reset_env(mock);
    {
        const char input[] = "/cygdrive/e\r\n/cygdrive/c/foo\r\n";
        const char expect[] = "e:/\r\nc:/foo\r\n";
        set_hex_env("MOCK_STDOUT_HEX", input, sizeof(input) - 1);
        run_proxy(proxy, "rev-parse --show-toplevel", NULL, 0, 0, &r);
        check_exit("rev-parse-crlf", r.exit_code, 0);
        check_bytes("rev-parse-crlf", r.out, r.out_len, expect, sizeof(expect) - 1);
        free_result(&r);
    }

    /* 4. rev-parse --sq stays raw */
    reset_env(mock);
    {
        const char input[] = "'/cygdrive/e/repo'\n";
        set_hex_env("MOCK_STDOUT_HEX", input, sizeof(input) - 1);
        run_proxy(proxy, "rev-parse --sq --show-toplevel", NULL, 0, 0, &r);
        check_exit("rev-parse-sq", r.exit_code, 0);
        check_bytes("rev-parse-sq", r.out, r.out_len, input, sizeof(input) - 1);
        free_result(&r);
    }

    /* 5. Global options including --attr-source before rev-parse */
    reset_env(mock);
    {
        const char input[] = "/cygdrive/e/repo\n";
        const char expect[] = "e:/repo\n";
        set_hex_env("MOCK_STDOUT_HEX", input, sizeof(input) - 1);
        run_proxy(proxy, "-C . --attr-source HEAD -c core.autocrlf=false rev-parse --show-toplevel",
                  NULL, 0, 0, &r);
        check_exit("global-opts-attr-source", r.exit_code, 0);
        check_bytes("global-opts-attr-source", r.out, r.out_len, expect, sizeof(expect) - 1);
        free_result(&r);
    }

    /* 6. worktree list --porcelain */
    reset_env(mock);
    {
        const char input[] = "worktree /cygdrive/e/main\nHEAD 1234\n/cygdrive/e/untouched\n\nworktree /cygdrive/d\n";
        const char expect[] = "worktree e:/main\nHEAD 1234\n/cygdrive/e/untouched\n\nworktree d:/\n";
        set_hex_env("MOCK_STDOUT_HEX", input, sizeof(input) - 1);
        run_proxy(proxy, "worktree list --porcelain", NULL, 0, 0, &r);
        check_exit("worktree-porcelain", r.exit_code, 0);
        check_bytes("worktree-porcelain", r.out, r.out_len, expect, sizeof(expect) - 1);
        free_result(&r);
    }

    /* 7. CYGWIN_PREFIX without trailing slash */
    reset_env(mock);
    {
        const char input[] = "/mnt/d/repo\n";
        const char expect[] = "d:/repo\n";
        SetEnvironmentVariableA("CYGWIN_PREFIX", "/mnt");
        set_hex_env("MOCK_STDOUT_HEX", input, sizeof(input) - 1);
        run_proxy(proxy, "rev-parse --show-toplevel", NULL, 0, 0, &r);
        check_exit("prefix-no-slash", r.exit_code, 0);
        check_bytes("prefix-no-slash", r.out, r.out_len, expect, sizeof(expect) - 1);
        free_result(&r);
    }

    /* 8. Raw binary passthrough + stderr + exit code */
    reset_env(mock);
    {
        const char input[] = { '/', 'c', 'y', 'g', 'd', 'r', 'i', 'v', 'e', '/', 'e', '\0', (char)0xff, '\n' };
        set_hex_env("MOCK_STDOUT_HEX", input, sizeof(input));
        SetEnvironmentVariableA("MOCK_STDERR", "warn: test\n");
        SetEnvironmentVariableA("MOCK_EXIT", "42");
        run_proxy(proxy, "show HEAD", NULL, 0, 0, &r);
        check_exit("raw-binary-exit", r.exit_code, 42);
        check_bytes("raw-binary-out", r.out, r.out_len, input, sizeof(input));
        check_bytes("raw-binary-err", r.err, r.err_len, "warn: test\n", 11);
        free_result(&r);
    }

    /* 9. Stdin forwarding */
    reset_env(mock);
    {
        const char payload[] = "hello\0world\n";
        SetEnvironmentVariableA("MOCK_MODE", "echo_stdin");
        run_proxy(proxy, "hash-object --stdin", payload, sizeof(payload) - 1, 0, &r);
        check_exit("stdin-forward", r.exit_code, 0);
        check_bytes("stdin-forward", r.out, r.out_len, payload, sizeof(payload) - 1);
        free_result(&r);
    }

    /* 10. Argument quoting: plain unquoted, glob & leading '@' quoted */
    reset_env(mock);
    {
        SetEnvironmentVariableA("MOCK_MODE", "cmdline");
        run_proxy(proxy, "stash show stash@{0} @HEAD user@example.com *.c \"\"", NULL, 0, 0, &r);
        check_exit("quote-cmdline", r.exit_code, 0);
        const char expect[] = "stash show \"stash@{0}\" \"@HEAD\" user@example.com \"*.c\" \"\"";
        check_bytes("quote-cmdline", r.out, r.out_len, expect, sizeof(expect) - 1);
        free_result(&r);
    }

    /* 11. Argument round-trip with spaces, quotes and backslashes */
    reset_env(mock);
    {
        SetEnvironmentVariableA("MOCK_MODE", "argv");
        run_proxy(proxy, "commit -m \"a \\\"b\\\" c\\\\\"", NULL, 0, 0, &r);
        check_exit("quote-roundtrip", r.exit_code, 0);
        const char expect[] = "commit\n-m\na \"b\" c\\\n";
        check_bytes("quote-roundtrip", r.out, r.out_len, expect, sizeof(expect) - 1);
        free_result(&r);
    }

    /* 12. Self-recursion protection */
    reset_env(mock);
    {
        SetEnvironmentVariableA("CYGWIN_GIT_BIN", proxy);
        run_proxy(proxy, "--version", NULL, 0, 0, &r);
        check_exit("self-recursion", r.exit_code, 1);
        if (!r.err || !strstr(r.err, "must not point to cyg-git itself")) {
            fprintf(stderr, "FAIL [self-recursion]: unexpected stderr: [%s]\n", r.err ? r.err : "(null)");
            ++g_failures;
        }
        free_result(&r);
    }

    /* 13. NULL stdout handle in OUTPUT_PATHS mode */
    reset_env(mock);
    {
        const char input[] = "/cygdrive/e/repo\n";
        set_hex_env("MOCK_STDOUT_HEX", input, sizeof(input) - 1);
        run_proxy(proxy, "rev-parse --show-toplevel", NULL, 0, 1, &r);
        check_exit("null-stdout-paths", r.exit_code, 0);
        free_result(&r);
    }

    if (g_failures) {
        fprintf(stderr, "%d test(s) failed.\n", g_failures);
        return 1;
    }
    printf("All cyg-git tests passed.\n");
    return 0;
}
