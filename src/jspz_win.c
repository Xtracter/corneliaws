/*
 * Native Windows JSPZ launcher for CorneliaWS.
 * Uses an optional local Java path override or an installed JDK; never a shell.
 * Copyright (c) CrazedoutSoft / Fredrik Roos
 * Distributed under the CorneliaWS license.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <errno.h>
#include "../include/jspz_win_paths.h"

#define PATH_CAP CORNY_JSPZ_PATH_CAP
#define CFG_CAP  4096

static int absolute_drive(const wchar_t *path) {
    return ((path[0] >= L'A' && path[0] <= L'Z') ||
            (path[0] >= L'a' && path[0] <= L'z')) &&
           path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
}

static int compose(wchar_t *out, const wchar_t *home, const wchar_t *suffix) {
    int n = swprintf(out, PATH_CAP, L"%ls\\%ls", home, suffix);
    return n >= 0 && n < PATH_CAP ? 0 : -1;
}

static int home_path(wchar_t *home) {
    DWORD n = GetEnvironmentVariableW(L"CORNELIA_HOME", home, PATH_CAP);
    if (n >= PATH_CAP) return -1;
    if (!n) {
        n = GetModuleFileNameW(NULL, home, PATH_CAP);
        if (!n || n >= PATH_CAP) return -1;
        wchar_t *slash = wcsrchr(home, L'\\');
        if (!slash) return -1;
        *slash = 0; /* bin */
        slash = wcsrchr(home, L'\\');
        if (!slash) return -1;
        *slash = 0; /* repository root */
    }
    return absolute_drive(home) && !wcschr(home, L'"') ? 0 : -1;
}

/* Optional administrator override. Return 1 only when the file is absent,
 * not when an existing override is malformed or unreadable. */
static int java_override(const wchar_t *home, wchar_t *java) {
    wchar_t file[PATH_CAP];
    if (compose(file, home, L"conf\\jspz-java.path")) return -1;
    FILE *fd = _wfopen(file, L"rb");
    if (!fd) return errno == ENOENT ? 1 : -1;
    char data[CFG_CAP + 1];
    size_t n = fread(data, 1, CFG_CAP, fd);
    int failed = ferror(fd) || !feof(fd);
    fclose(fd);
    if (failed || !n) return -1;
    while (n && (data[n-1] == '\r' || data[n-1] == '\n')) --n;
    size_t start = n >= 3 && (unsigned char)data[0] == 0xef &&
        (unsigned char)data[1] == 0xbb && (unsigned char)data[2] == 0xbf ? 3 : 0;
    while (start < n && (data[start] == ' ' || data[start] == '\t')) ++start;
    while (n > start && (data[n-1] == ' ' || data[n-1] == '\t')) --n;
    if (n - start >= 2 && data[start] == '"' && data[n-1] == '"') {
        ++start; --n;  /* allow a single balanced enclosing quote pair */
    }
    if (n <= start) return -1;
    for (size_t i = start; i < n; ++i)
        if ((unsigned char)data[i] < 32 || data[i] == '"') return -1;
    int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                    data + start, (int)(n - start),
                                    java, PATH_CAP - 1);
    if (chars <= 0) return -1;
    java[chars] = 0;
    return corny_jspz_java_valid(java) ? 0 : -1;
}

static int java_path(const wchar_t *home, wchar_t *java) {
    int override = java_override(home, java);
    if (override == 0) return 0;
    if (override < 0) {
        fprintf(stderr, "JSPZ: invalid conf/jspz-java.path override. Fix or remove it.\n");
        return -1;
    }
    /* A Cornelia CGI child receives just the selected absolute JDK executable,
       not the server's environment or PATH. Standalone use can discover Java. */
    DWORD n = GetEnvironmentVariableW(L"CORNY_JSPZ_JAVA", java, PATH_CAP);
    if (n && n < PATH_CAP && corny_jspz_java_valid(java)) return 0;
    if (!corny_jspz_default_java(java, PATH_CAP)) return 0;
    fprintf(stderr, "JSPZ: no JDK java.exe found. Set JAVA_HOME or put a JDK on PATH.\n");
    return -1;
}

static int run_java(const wchar_t *java, const wchar_t *runner,
                    const wchar_t *page, const wchar_t *home) {
    size_t cap = wcslen(java) + wcslen(runner) + wcslen(page) + 10;
    wchar_t *command = malloc(cap * sizeof(*command));
    if (!command) return 1;
    if (swprintf(command, cap, L"\"%ls\" \"%ls\" \"%ls\"", java, runner, page) < 0) {
        free(command);
        return 1;
    }

    /* Duplicate only the three stdio handles and explicitly allow-list them.
       When invoked by Cornelia CGI, Java remains in the existing worker job,
       subject to its timeout, process limit, and output bounds. */
    const DWORD ids[] = {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE};
    HANDLE inherited[3] = {NULL, NULL, NULL};
    STARTUPINFOEXW si = {0};
    PROCESS_INFORMATION process = {0};
    SIZE_T size = 0;
    int initialized = 0, result = 1;
    for (int i = 0; i < 3; ++i) {
        HANDLE source = GetStdHandle(ids[i]);
        if (!source || source == INVALID_HANDLE_VALUE ||
            !DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(),
                &inherited[i], 0, TRUE, DUPLICATE_SAME_ACCESS)) goto done;
    }
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = inherited[0];
    si.StartupInfo.hStdOutput = inherited[1];
    si.StartupInfo.hStdError = inherited[2];
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    if (!size) goto done;
    si.lpAttributeList = malloc(size);
    if (!si.lpAttributeList ||
        !InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size))
        goto done;
    initialized = 1;
    if (!UpdateProcThreadAttribute(si.lpAttributeList, 0,
            PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited),
            NULL, NULL)) goto done;
    if (!CreateProcessW(java, command, NULL, NULL, TRUE,
            EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
            NULL, home, &si.StartupInfo, &process)) goto done;
    if (WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0) {
        DWORD code;
        if (GetExitCodeProcess(process.hProcess, &code)) result = code == 0 ? 0 : 1;
    }
done:
    if (!process.hProcess)
        fprintf(stderr, "JSPZ: unable to launch Java (Windows error %lu).\n",
                (unsigned long)GetLastError());
    if (process.hThread) CloseHandle(process.hThread);
    if (process.hProcess) CloseHandle(process.hProcess);
    if (initialized) DeleteProcThreadAttributeList(si.lpAttributeList);
    free(si.lpAttributeList);
    for (int i = 0; i < 3; ++i)
        if (inherited[i]) CloseHandle(inherited[i]);
    free(command);
    return result;
}

int wmain(int argc, wchar_t **argv) {
    if (argc != 2) {
        fprintf(stderr, "Usage: jspz.exe PAGE.jspz\n");
        return 1;
    }
    wchar_t home[PATH_CAP], java[PATH_CAP], runner[PATH_CAP], page[PATH_CAP];
    if (home_path(home)) {
        fprintf(stderr, "JSPZ: invalid CORNELIA_HOME.\n");
        return 1;
    }
    if (java_path(home, java)) return 1;
    if (!SetEnvironmentVariableW(L"CORNELIA_HOME", home) ||
        compose(runner, home, L"jspz\\Jspz.java")) return 1;
    DWORD n = GetFullPathNameW(argv[1], PATH_CAP, page, NULL);
    if (!n || n >= PATH_CAP || wcschr(page, L'"')) {
        fprintf(stderr, "JSPZ: invalid template path.\n");
        return 1;
    }
    return run_java(java, runner, page, home);
}
