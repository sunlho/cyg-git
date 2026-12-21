#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <shellapi.h>

#ifdef __MINGW32__
int _CRT_glob = 0;
#endif

static void write_all(HANDLE handle, const char *data, DWORD len)
{
    while (len > 0) {
        DWORD written = 0;
        if (!WriteFile(handle, data, len, &written, NULL) || !written)
            break;
        data += written;
        len -= written;
    }
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void write_hex_env(HANDLE out)
{
    const char *hex = getenv("MOCK_STDOUT_HEX");
    if (!hex)
        return;
    size_t len = strlen(hex);
    char *buf = malloc(len / 2 + 1);
    if (!buf)
        return;
    DWORD count = 0;
    for (size_t i = 0; i + 1 < len; i += 2) {
        int hi = hex_nibble(hex[i]);
        int lo = hex_nibble(hex[i + 1]);
        if (hi >= 0 && lo >= 0)
            buf[count++] = (char)((hi << 4) | lo);
    }
    write_all(out, buf, count);
    free(buf);
}

static void write_cmdline_after_exe(HANDLE out)
{
    const wchar_t *raw = GetCommandLineW();
    const wchar_t *p = raw;
    if (*p == L'"') {
        ++p;
        while (*p && *p != L'"')
            ++p;
        if (*p == L'"')
            ++p;
    } else {
        while (*p && *p != L' ' && *p != L'\t')
            ++p;
    }
    while (*p == L' ' || *p == L'\t')
        ++p;

    int utf8_len = WideCharToMultiByte(CP_UTF8, 0, p, -1, NULL, 0, NULL, NULL);
    if (utf8_len > 1) {
        char *buf = malloc((size_t)utf8_len);
        if (buf) {
            WideCharToMultiByte(CP_UTF8, 0, p, -1, buf, utf8_len, NULL, NULL);
            write_all(out, buf, (DWORD)(utf8_len - 1));
            free(buf);
        }
    }
}

static void write_parsed_argv(HANDLE out)
{
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        return;
    for (int i = 1; i < argc; ++i) {
        int utf8_len = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, NULL, 0, NULL, NULL);
        if (utf8_len > 0) {
            char *buf = malloc((size_t)utf8_len);
            if (buf) {
                WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, buf, utf8_len, NULL, NULL);
                write_all(out, buf, (DWORD)(utf8_len - 1));
                write_all(out, "\n", 1);
                free(buf);
            }
        }
    }
    LocalFree(argv);
}

static void echo_stdin(HANDLE out)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(in, buf, sizeof(buf), &n, NULL) && n > 0)
        write_all(out, buf, n);
}

int main(void)
{
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    const char *stderr_msg = getenv("MOCK_STDERR");
    if (stderr_msg && *stderr_msg)
        write_all(err, stderr_msg, (DWORD)strlen(stderr_msg));

    const char *mode = getenv("MOCK_MODE");
    if (!mode || !strcmp(mode, "stdout_hex")) {
        write_hex_env(out);
    } else if (!strcmp(mode, "cmdline")) {
        write_cmdline_after_exe(out);
    } else if (!strcmp(mode, "argv")) {
        write_parsed_argv(out);
    } else if (!strcmp(mode, "echo_stdin")) {
        echo_stdin(out);
    }

    const char *exit_str = getenv("MOCK_EXIT");
    return exit_str ? atoi(exit_str) : 0;
}
