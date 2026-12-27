/*
 * Native Windows JSPZ Java discovery. Only explicitly named absolute
 * directories are examined; never search the current directory or use a shell.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>
#include <stdlib.h>
#include <wctype.h>
#include "../include/jspz_win_paths.h"

static int absolute_drive(const wchar_t *path) {
    return path && wcslen(path) >= 3 &&
           ((path[0] >= L'A' && path[0] <= L'Z') ||
            (path[0] >= L'a' && path[0] <= L'z')) &&
           path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
}

int corny_jspz_java_valid(const wchar_t *path) {
    if (!absolute_drive(path) || wcschr(path, L'"')) return 0;
    for (const wchar_t *p = path; *p; ++p)
        if (*p < 32) return 0;
    const wchar_t *name = path;
    for (const wchar_t *p = path; *p; ++p)
        if (*p == L'\\' || *p == L'/') name = p+1;
    if (_wcsicmp(name, L"java.exe")) return 0;
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

/* Trim whitespace and optional enclosing quotes in the trusted environment
 * values. Quotes are never passed to Windows as part of the executable path. */
static wchar_t *clean_directory(wchar_t *value) {
    while (iswspace(*value)) ++value;
    size_t n = wcslen(value);
    while (n && iswspace(value[n-1])) value[--n] = 0;
    if (n >= 2 && value[0] == L'"' && value[n-1] == L'"') {
        value[n-1] = 0;
        ++value;
    }
    return value;
}

static int candidate(wchar_t *dir, const wchar_t *suffix,
                     wchar_t *out, size_t cap) {
    dir = clean_directory(dir);
    if (!absolute_drive(dir) || wcschr(dir, L'"')) return -1;
    size_t len = wcslen(dir), extra = wcslen(suffix);
    if (len + 1 + extra + 1 > cap) return -1;
    /* Use a separator only when one is not already present. */
    const wchar_t *sep = dir[len-1] == L'\\' || dir[len-1] == L'/' ? L"" : L"\\";
    int n = swprintf(out, cap, L"%ls%ls%ls", dir, sep, suffix);
    if (n < 0 || (size_t)n >= cap || !corny_jspz_java_valid(out)) return -1;
    return 0;
}

int corny_jspz_default_java(wchar_t *out, size_t cap) {
    if (!out || !cap) return -1;
    out[0] = 0;
    wchar_t *value = malloc(CORNY_JSPZ_PATH_CAP * sizeof(*value));
    if (!value) return -1;
    int result = -1;
    DWORD n = GetEnvironmentVariableW(L"JAVA_HOME", value, CORNY_JSPZ_PATH_CAP);
    if (n && n < CORNY_JSPZ_PATH_CAP &&
        !candidate(value, L"bin\\java.exe", out, cap)) {
        result = 0;
        goto done;
    }
    n = GetEnvironmentVariableW(L"PATH", value, CORNY_JSPZ_PATH_CAP);
    if (!n || n >= CORNY_JSPZ_PATH_CAP) goto done;
    /* Unlike normal SearchPath, ignore empty and relative entries and never
       implicitly examine the application's directory or the working directory. */
    for (wchar_t *entry = value;;) {
        wchar_t *next = wcschr(entry, L';');
        if (next) *next = 0;
        if (!candidate(entry, L"java.exe", out, cap)) {
            result = 0;
            break;
        }
        if (!next) break;
        entry = next + 1;
    }
done:
    if (result) out[0] = 0;
    free(value);
    return result;
}
