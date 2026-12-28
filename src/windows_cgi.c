/*
 * Native Windows CGI for CorneliaWS.
 * This module is used by the native Windows development listener.
 * Configured CGI programs run with the Windows account of the server.
 */
#include "../include/platform_win.h"
#include "../include/cgi_response.h"
#include "../include/http_auth.h"
#include "../include/jspz_win_paths.h"
#include "../include/misc.h"
#include <ctype.h>
#include <limits.h>
#include <stdlib.h>

#define CGI_ROUTE "/cgi-bin/"
#define CGI_TIMEOUT_MS 15000UL
#define CGI_OUTPUT_LIMIT (8U * 1024U * 1024U)
#define CGI_ENV_LIMIT 30000U
#define CGI_PATH_CAP 4096

static int absolute_exe(const char *p) {
    size_t n = strlen(p);
    return n >= 7 && ((p[0] >= 'A' && p[0] <= 'Z') ||
                      (p[0] >= 'a' && p[0] <= 'z')) &&
           p[1] == ':' && (p[2] == '/' || p[2] == '\\') &&
           !_stricmp(p+n-4, ".exe") && !strchr(p, '"');
}

static const cgi_exec *mapping(const server_conf *conf, const char *filename) {
    const char *ext = strrchr(filename, '.');
    if (!ext) return NULL;
    for (int i = 0; i < MAX_EXEC_DEF && conf->exec_c[i]; ++i)
        if (!_stricmp(ext, conf->exec_c[i]->ext))
            return conf->exec_c[i];
    return NULL;
}

static int jspz_extension(const char *ext) {
    return !_stricmp(ext, ".jspz") || !_stricmp(ext, ".jsp");
}

static int jspz_mapping(const cgi_exec *entry) {
    if (!jspz_extension(entry->ext)) return 0;
    if (!strcmp(entry->exec, "[jspz]")) return 1;
    const char *name = entry->exec;
    for (const char *p = name; *p; ++p)
        if (*p == '/' || *p == '\\') name = p+1;
    return !_stricmp(name, "jspz.exe");
}

int corny_win_cgi_extension(const server_conf *conf, const char *filename) {
    return mapping(conf, filename) != NULL;
}

int corny_win_cgi_config(const server_conf *conf) {
    if (!conf->exec_c[0]) return 0;
    if (!conf->cgi_bin[0]) {
        fprintf(stderr, "Windows CGI needs server.cgi-bin (e.g. cgi-bin).\n");
        return -1;
    }
    for (int i = 0; i < MAX_EXEC_DEF && conf->exec_c[i]; ++i) {
        const cgi_exec *entry = conf->exec_c[i];
        if (entry->ext[0] != '.' || !entry->ext[1]) goto invalid;
        for (const char *p = entry->ext+1; *p; ++p)
            if (!isalnum((unsigned char)*p)) goto invalid;
        for (int j = 0; j < i; ++j)
            if (!_stricmp(entry->ext, conf->exec_c[j]->ext)) goto invalid;
        if (!strcmp(entry->exec, "[native]")) {
            if (_stricmp(entry->ext, ".cgi") && _stricmp(entry->ext, ".exe"))
                goto invalid;
        } else if (!strcmp(entry->exec, "[jspz]")) {
            if (!jspz_extension(entry->ext)) goto invalid;
        } else if (!absolute_exe(entry->exec)) {
            goto invalid;
        }
    }
    return 0;
invalid:
    fprintf(stderr, "Invalid Windows CGI mapping. Use .cgi=[native], "
                    ".exe=[native], .jspz=[jspz], or an absolute .exe interpreter path.\n");
    return -1;
}

/* Native programs stay in the flat, dedicated CGI directory.
   Explicitly mapped interpreters may also run scripts in the document root.
   Authentication and the isolated upload dispatch happen before CGI routing. */
int corny_win_cgi_route(const http_request *request, const server_conf *conf) {
    const cgi_exec *entry = mapping(conf, request->file);
    if (!request->file[0] || !entry) return 0;
    char uri[CGI_PATH_CAP];
    int n = snprintf(uri, sizeof(uri), "%s%s", request->path, request->file);
    if (n <= 0 || (size_t)n >= sizeof(uri)) return 0;

    if (!_stricmp(request->path, CGI_ROUTE)) return conf->cgi_bin[0] != '\0';
    if (!conf->www_root[0] || corny_auth_prefix(uri, "/cgi-bin") ||
        corny_auth_prefix(uri, "/uploads")) return 0;

    /* Never execute native binaries from www, even with an alternate mapping. */
    return strcmp(entry->exec, "[native]") &&
           _stricmp(entry->ext, ".cgi") && _stricmp(entry->ext, ".exe");
}

static int final_dos_path(HANDLE h, char *out, DWORD cap) {
    char path[CGI_PATH_CAP];
    DWORD n = GetFinalPathNameByHandleA(h, path, sizeof(path),
                                      FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    /* Use normal absolute drive paths; this preview intentionally excludes
       UNC/extended/device paths and names outside the ordinary MAX_PATH limit. */
    if (!n || n >= sizeof(path) || strncmp(path, "\\\\?\\", 4) ||
        n < 7 || path[5] != ':' || path[6] != '\\' ||
        n-4 >= cap || n-4 >= MAX_PATH) return -1;
    memcpy(out, path+4, n-4+1);
    return 0;
}

typedef struct {
    /* At most one handle per path component, plus the configured root. */
    HANDLE directories[MAX_PATH / 2 + 1];
    size_t directory_count;
    HANDLE file;
    char root[MAX_PATH]; /* script's working directory */
    char script[MAX_PATH];
} cgi_script;

static void close_script(cgi_script *s) {
    if (s->file != INVALID_HANDLE_VALUE) CloseHandle(s->file);
    while (s->directory_count)
        CloseHandle(s->directories[--s->directory_count]);
}

static const char *path_error(void) {
    DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ?
        "404 Not Found" : "403 Forbidden";
}

/* Open each directory itself (not a junction target). Keep handles open
   without write/delete sharing until CGI exits, so directory components
   cannot be replaced via ordinary rename or reparse-point operations. */
static const char *pin_directory(cgi_script *s, const char *path,
                                 char actual[MAX_PATH]) {
    if (s->directory_count == sizeof(s->directories)/sizeof(s->directories[0]))
        return "403 Forbidden";
    HANDLE h = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
        NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS |
        FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) return path_error();
    s->directories[s->directory_count++] = h;
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(h, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT |
                                  FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ||
        final_dos_path(h, actual, MAX_PATH))
        return "403 Forbidden";
    return NULL;
}

static int append_component(char path[MAX_PATH], const char *component, size_t n) {
    size_t len = strlen(path);
    int separator = len && path[len-1] != '\\';
    if (!n || len + separator + n >= MAX_PATH) return -1;
    if (separator) path[len++] = '\\';
    memcpy(path+len, component, n);
    path[len+n] = '\0';
    return 0;
}

/* Only exact, ordinary paths are executable. Pin every directory and the
   script, reject links/aliases, and recheck authorization on the final URL. */
static const char *resolve_script(const http_request *request,
                                  const server_conf *conf, cgi_script *s) {
    int dedicated = !_stricmp(request->path, CGI_ROUTE);
    s->directory_count = 0;
    s->file = INVALID_HANDLE_VALUE;
    const char *error = pin_directory(s,
        dedicated ? conf->cgi_bin : conf->www_root, s->root);
    if (error) return error;

    /* Preserve the separate native CGI directory. */
    if (dedicated) {
        HANDLE doc = CreateFileA(conf->www_root, FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (doc != INVALID_HANDLE_VALUE) {
            char doc_path[MAX_PATH];
            int invalid_doc = final_dos_path(doc, doc_path, sizeof(doc_path));
            CloseHandle(doc);
            if (invalid_doc) return "403 Forbidden";
            size_t doc_len = strlen(doc_path);
            while (doc_len && doc_path[doc_len-1] == '\\') --doc_len;
            if (!_strnicmp(s->root, doc_path, doc_len) &&
                (!s->root[doc_len] || s->root[doc_len] == '\\'))
                return "403 Forbidden";
        } else {
            /* Unavailable document roots must not waive the separation check. */
            return "403 Forbidden";
        }
    }

    size_t root_len = strlen(s->root);
    while (root_len && s->root[root_len-1] == '\\') --root_len;
    char candidate[MAX_PATH], actual[MAX_PATH];
    strcpy(candidate, s->root);

    if (!dedicated) {
        /* corny_win_parse_target already validated all URI components. */
        const char *p = request->path + 1;
        while (*p) {
            const char *slash = strchr(p, '/');
            if (!slash || append_component(candidate, p, (size_t)(slash-p)))
                return "403 Forbidden";
            error = pin_directory(s, candidate, actual);
            if (error) return error;
            if (_stricmp(candidate, actual)) return "403 Forbidden";
            strcpy(candidate, actual);
            p = slash + 1;
        }
    }

    strcpy(s->root, candidate); /* run from the script's containing directory */
    if (append_component(candidate, request->file, strlen(request->file)))
        return "403 Forbidden";
    s->file = CreateFileA(candidate, GENERIC_READ, FILE_SHARE_READ, NULL,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (s->file == INVALID_HANDLE_VALUE) return path_error();

    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(s->file) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(s->file, &info) ||
        info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN |
                                  FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        final_dos_path(s->file, s->script, sizeof(s->script)) ||
        _stricmp(candidate, s->script)) return "403 Forbidden";

    char resolved[MAX_PATH + sizeof(CGI_ROUTE)];
    if (s->script[root_len] != '\\') return "403 Forbidden";
    int n = snprintf(resolved, sizeof(resolved), "%s%s",
        dedicated ? CGI_ROUTE : "/", s->script + root_len + 1);
    if (n <= 0 || (size_t)n >= sizeof(resolved)) return "403 Forbidden";
    for (char *p = resolved; *p; ++p)
        if (*p == '\\') *p = '/';
    http_request canonical = {0};
    if (corny_win_parse_target(resolved, &canonical) ||
        !corny_auth_canonical(request, conf, resolved)) return "403 Forbidden";
    return NULL;
}

/* CGI environment is independent of the worker environment. No inherited
   passwords, tokens, HTTP_PROXY, Authorization or client-controlled PATH. */
typedef struct {
    char *items[MAX_ENV_VARS];
    size_t count;
    size_t bytes;
} cgi_env;

static void free_env(cgi_env *e) {
    for (size_t i = 0; i < e->count; ++i) free(e->items[i]);
}

static int add_env(cgi_env *e, const char *name, const char *value) {
    size_t n = strlen(name), v = strlen(value);
    if (e->count >= MAX_ENV_VARS || n + v + 2 > CGI_ENV_LIMIT - e->bytes ||
        strchr(name, '=')) return -1;
    for (size_t i = 0; i < e->count; ++i)
        if (!_strnicmp(e->items[i], name, n) && e->items[i][n] == '=')
            return -1; /* Ambiguous mapped request header. */
    for (size_t i = 0; i < v; ++i)
        if (((unsigned char)value[i] < 32 && value[i] != '\t') ||
            (unsigned char)value[i] == 127) return -1;
    char *item = malloc(n + v + 2);
    if (!item) return -1;
    memcpy(item, name, n);
    item[n] = '=';
    memcpy(item+n+1, value, v+1);
    e->items[e->count++] = item;
    e->bytes += n + v + 2;
    return 0;
}

static int env_compare(const void *a, const void *b) {
    const char *left = *(const char *const *)a;
    const char *right = *(const char *const *)b;
    /* Compare variable names only; '=' is not part of the name. ASCII names
       are sorted case-insensitively as required by CreateProcess. */
    while (*left && *right && *left != '=' && *right != '=') {
        int l = toupper((unsigned char)*left++);
        int r = toupper((unsigned char)*right++);
        if (l != r) return l-r;
    }
    return (*left == '=') ? (*right == '=' ? 0 : -1) : 1;
}

static int skip_http_header(const char *name, size_t n) {
    static const char *const blocked[] = {
        "Content-Length", "Content-Type", "Authorization", "Proxy-Authorization",
        "Proxy", "Connection", "Proxy-Connection", "Transfer-Encoding", "TE",
        "Trailer", "Upgrade", "Keep-Alive", "Expect", NULL
    };
    for (int i = 0; blocked[i]; ++i)
        if (strlen(blocked[i]) == n && !_strnicmp(blocked[i], name, n)) return 1;
    return 0;
}

static int connection_nominates(const http_request *req, const char *name, size_t n) {
    for (int i = 0; i < req->headers_len; ++i) {
        const char *p = req->headers[i];
        if (_strnicmp(p, "Connection=", 11)) continue;
        p += 11;
        while (*p) {
            while (*p == ' ' || *p == '\t' || *p == ',') ++p;
            const char *start = p;
            while (*p && *p != ',') ++p;
            const char *end = p;
            while (end > start && (end[-1] == ' ' || end[-1] == '\t')) --end;
            if ((size_t)(end-start) == n && !_strnicmp(start, name, n)) return 1;
        }
    }
    return 0;
}

static char *build_env(const http_request *req, const server_conf *conf,
                       const cgi_script *s, const cgi_exec *entry) {
    cgi_env e = {{0}, 0, 1}; /* extra terminating NUL */
    char *block = NULL;
    char windows[MAX_PATH], temp[MAX_PATH], docroot[MAX_PATH], path[2*MAX_PATH];
    char content_len[24], port[24], uri[CGI_PATH_CAP], script_name[CGI_PATH_CAP];
    UINT win_len = GetWindowsDirectoryA(windows, sizeof(windows));
    DWORD temp_len = GetTempPathA(sizeof(temp), temp);
    DWORD doc_len = GetFullPathNameA(conf->www_root, sizeof(docroot), docroot, NULL);
    if (!win_len || win_len >= sizeof(windows) ||
        !temp_len || temp_len >= sizeof(temp) ||
        !doc_len || doc_len >= sizeof(docroot)) goto done;
    int n = snprintf(path, sizeof(path), "%s\\System32;%s", windows, windows);
    if (n < 0 || (size_t)n >= sizeof(path)) goto done;

    snprintf(content_len, sizeof(content_len), "%d", req->post_data_len);
    /* Use the accepted socket's actual local endpoint, not 0.0.0.0 or a
     * hard-coded loopback address when the listener is on a LAN interface. */
    struct sockaddr_in local;
    int local_len = sizeof(local);
    char local_ip[INET_ADDRSTRLEN];
    if (getsockname(req->sockfd, (struct sockaddr *)&local, &local_len) == SOCKET_ERROR ||
        local.sin_family != AF_INET ||
        !inet_ntop(AF_INET, &local.sin_addr, local_ip, sizeof(local_ip))) goto done;
    snprintf(port, sizeof(port), "%u", (unsigned int)ntohs(local.sin_port));
    n = snprintf(script_name, sizeof(script_name), "%s%s", req->path, req->file);
    if (n < 0 || (size_t)n >= sizeof(script_name)) goto done;
    n = snprintf(uri, sizeof(uri), "%s%s%s", script_name,
                 req->query_string[0] ? "?" : "", req->query_string);
    if (n < 0 || (size_t)n >= sizeof(uri)) goto done;

    const char *type = NULL;
    for (int i = 0; i < req->headers_len; ++i) {
        if (!_strnicmp(req->headers[i], "Content-Type=", 13)) {
            if (type) goto done;
            type = req->headers[i]+13;
        }
    }
    const char *home = getenv("CORNELIA_HOME");
    const char *pairs[][2] = {
        {"SystemRoot", windows}, {"WINDIR", windows}, {"PATH", path},
        {"TEMP", temp}, {"TMP", temp}, {"CORNELIA_HOME", home ? home : ""},
        {"GATEWAY_INTERFACE", "CGI/1.1"},
        {"SERVER_SOFTWARE", "CorneliaWS/2.0"},
        {"SERVER_NAME", !strcmp(local_ip, "127.0.0.1") ? "localhost" : local_ip},
        {"SERVER_ADDR", local_ip},
        {"SERVER_PORT", port}, {"SERVER_PROTOCOL", req->httpv},
        {"REQUEST_SCHEME", req->cSSL ? "https" : "http"},
        {"HTTPS", req->cSSL ? "on" : "off"},
        {"REQUEST_METHOD", req->method}, {"REQUEST_URI", uri},
        {"QUERY_STRING", req->query_string}, {"SCRIPT_NAME", script_name},
        {"SCRIPT_FILENAME", s->script}, {"DOCUMENT_ROOT", docroot},
        {"REMOTE_ADDR", req->clientIP}, {"CONTENT_LENGTH", content_len},
        {"CONTENT_TYPE", type ? type : ""}, {"REDIRECT_STATUS", "200"},
        {NULL, NULL}
    };
    for (size_t i = 0; pairs[i][0]; ++i)
        if (add_env(&e, pairs[i][0], pairs[i][1])) goto done;
    /* Discover Java in the trusted server environment, not the sanitized CGI
       PATH. Forward only the selected executable and only to JSPZ. */
    if (jspz_mapping(entry)) {
        wchar_t *jdk = malloc(CORNY_JSPZ_PATH_CAP * sizeof(*jdk));
        if (!jdk) goto done;
        char selected[CGI_PATH_CAP];
        int bytes = 0;
        BOOL substituted = FALSE;
        if (!corny_jspz_default_java(jdk, CORNY_JSPZ_PATH_CAP)) {
            if (GetACP() == CP_UTF8)
                bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                    jdk, -1, selected, sizeof(selected), NULL, NULL);
            else
                bytes = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS,
                    jdk, -1, selected, sizeof(selected), NULL, &substituted);
        }
        free(jdk);
        if (bytes && !substituted && add_env(&e, CORNY_JSPZ_ENV_NAME, selected))
            goto done;
    }
    if (req->authenticated_user[0] &&
        (add_env(&e, "REMOTE_USER", req->authenticated_user) ||
         add_env(&e, "AUTH_TYPE", "Basic"))) goto done;

    for (int i = 0; i < req->headers_len; ++i) {
        const char *header = req->headers[i];
        const char *value = strchr(header, '=');
        if (!value) goto done;
        size_t len = (size_t)(value-header);
        if (skip_http_header(header, len) || connection_nominates(req, header, len))
            continue;
        char key[1024] = "HTTP_";
        if (!len || len + 6 > sizeof(key)) goto done;
        /* Ignore unusual header names rather than permit key injection or
           ambiguous punctuation. '_' is not accepted from the wire. */
        int allowed = 1;
        for (size_t j = 0; j < len; ++j) {
            unsigned char c = (unsigned char)header[j];
            if (c == '-') key[5+j] = '_';
            else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                     (c >= '0' && c <= '9'))
                key[5+j] = (char)toupper(c);
            else { allowed = 0; break; }
        }
        if (!allowed) continue;
        key[5+len] = '\0';
        if (add_env(&e, key, value+1)) goto done;
    }

    qsort(e.items, e.count, sizeof(e.items[0]), env_compare);
    block = malloc(e.bytes);
    if (block) {
        char *p = block;
        for (size_t i = 0; i < e.count; ++i) {
            size_t len = strlen(e.items[i])+1;
            memcpy(p, e.items[i], len);
            p += len;
        }
        *p = '\0';
    }
done:
    free_env(&e);
    return block;
}

typedef struct {
    HANDLE pipe;
    const unsigned char *data;
    size_t length;
    volatile LONG stop;
} cgi_input;

static DWORD WINAPI feed_stdin(void *arg) {
    cgi_input *input = arg;
    size_t offset = 0;
    while (offset < input->length &&
           !InterlockedCompareExchange(&input->stop, 0, 0)) {
        DWORD n = 0;
        DWORD amount = (DWORD)(input->length-offset);
        if (amount > 16384) amount = 16384;
        if (!WriteFile(input->pipe, input->data+offset, amount, &n, NULL) || !n)
            break; /* A CGI program may choose not to read the entire body. */
        offset += n;
    }
    CloseHandle(input->pipe); /* EOF, even for an empty request. */
    return 0;
}

static HANDLE cgi_stderr(SECURITY_ATTRIBUTES *sa) {
    HANDLE h = CreateFileA("log\\cgi-error.log", FILE_APPEND_DATA,
                          FILE_SHARE_READ | FILE_SHARE_WRITE,
                          sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        h = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        sa, OPEN_EXISTING, 0, NULL);
    return h;
}

typedef struct {
    unsigned char *data;
    size_t length;
    size_t capacity;
} capture;

static int append_capture(capture *out, const unsigned char *data, size_t length) {
    if (length > CGI_OUTPUT_LIMIT-out->length) return -1;
    size_t needed = out->length + length;
    if (needed > out->capacity) {
        size_t cap = out->capacity ? out->capacity : 16384;
        while (cap < needed) cap *= 2;
        if (cap > CGI_OUTPUT_LIMIT) cap = CGI_OUTPUT_LIMIT;
        unsigned char *p = realloc(out->data, cap);
        if (!p) return -1;
        out->data = p;
        out->capacity = cap;
    }
    memcpy(out->data+out->length, data, length);
    out->length = needed;
    return 0;
}

/* Read without a pipe deadlock. stdin is fed by a separate bounded writer;
   stdout is drained while the child is alive. No HTTP bytes are sent until
   the complete bounded CGI response has been validated. */
static const char *capture_child(HANDLE process, HANDLE stdout_read, capture *out) {
    ULONGLONG start = GetTickCount64();
    int eof = 0;
    unsigned char buffer[16384];
    for (;;) {
        if (GetTickCount64()-start >= CGI_TIMEOUT_MS) return "504 Gateway Timeout";
        DWORD state = WaitForSingleObject(process, 0);
        if (state == WAIT_FAILED) return "502 Bad Gateway";
        int exited = state == WAIT_OBJECT_0;
        DWORD available = 0;
        if (!eof && !PeekNamedPipe(stdout_read, NULL, 0, NULL, &available, NULL)) {
            if (GetLastError() != ERROR_BROKEN_PIPE) return "502 Bad Gateway";
            eof = 1;
        }
        if (available) {
            DWORD amount = available > sizeof(buffer) ? (DWORD)sizeof(buffer) : available;
            DWORD n = 0;
            if (!ReadFile(stdout_read, buffer, amount, &n, NULL) || !n)
                return "502 Bad Gateway";
            if (append_capture(out, buffer, n)) return "502 Bad Gateway";
        } else if (exited) {
            DWORD code;
            if (!GetExitCodeProcess(process, &code) || code != 0)
                return "502 Bad Gateway";
            return NULL;
        } else {
            Sleep(5);
        }
    }
}

/* No shell, no application/PATH search, no command-line args from HTTP.
   Only the script and the configured .exe interpreter form the command line.
   Only the three explicitly selected stdio handles are inherited. */
static const char *run_cgi(const http_request *request, const cgi_exec *entry,
                           const cgi_script *s, char *env, capture *out) {
    const char *error = "502 Bad Gateway";
    char exe[MAX_PATH], cmd[2*MAX_PATH+8];
    if (!strcmp(entry->exec, "[native]")) {
        strcpy(exe, s->script);
    } else {
        const char *interpreter = !strcmp(entry->exec, "[jspz]")
            ? "bin/jspz.exe" : entry->exec;
        DWORD n = GetFullPathNameA(interpreter, sizeof(exe), exe, NULL);
        if (!n || n >= sizeof(exe) || !absolute_exe(exe)) return error;
    }
    int n = !strcmp(entry->exec, "[native]")
        ? snprintf(cmd, sizeof(cmd), "\"%s\"", exe)
        : snprintf(cmd, sizeof(cmd), "\"%s\" \"%s\"", exe, s->script);
    if (n < 0 || (size_t)n >= sizeof(cmd)) return error;

    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE stdin_read = NULL, stdin_write = NULL;
    HANDLE stdout_read = NULL, stdout_write = NULL;
    HANDLE stderr_file = INVALID_HANDLE_VALUE, job = NULL, writer = NULL;
    PROCESS_INFORMATION process = {0};
    STARTUPINFOEXA si = {0};
    SIZE_T size = 0;
    int attr_initialized = 0, assigned = 0, started = 0;
    const char *stage = "create pipes";
    cgi_input input = {0};

    si.StartupInfo.cb = sizeof(si);
    if (!CreatePipe(&stdin_read, &stdin_write, &sa, 0) ||
        !SetHandleInformation(stdin_write, HANDLE_FLAG_INHERIT, 0) ||
        !CreatePipe(&stdout_read, &stdout_write, &sa, 0) ||
        !SetHandleInformation(stdout_read, HANDLE_FLAG_INHERIT, 0)) goto done;
    stage = "open CGI stderr";
    stderr_file = cgi_stderr(&sa);
    if (stderr_file == INVALID_HANDLE_VALUE) goto done;

    HANDLE inherited[] = {stdin_read, stdout_write, stderr_file};
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = stdin_read;
    si.StartupInfo.hStdOutput = stdout_write;
    si.StartupInfo.hStdError = stderr_file;
    stage = "build inherited handle list";
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    si.lpAttributeList = malloc(size);
    if (!si.lpAttributeList ||
        !InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size))
        goto done;
    attr_initialized = 1;
    if (!UpdateProcThreadAttribute(si.lpAttributeList, 0,
            PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited),
            NULL, NULL)) goto done;

    stage = "create CGI job";
    job = CreateJobObjectA(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit = 8;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                          &limits, sizeof(limits))) goto done;

    stage = "CreateProcess";
    if (!CreateProcessA(exe, cmd, NULL, NULL, TRUE,
            EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_NO_WINDOW,
            env, s->root, &si.StartupInfo, &process)) {
        goto done;
    }
    stage = "AssignProcessToJobObject";
    if (!AssignProcessToJobObject(job, process.hProcess)) goto done;
    assigned = 1;
    CloseHandle(stdin_read); stdin_read = NULL;
    CloseHandle(stdout_write); stdout_write = NULL;
    CloseHandle(stderr_file); stderr_file = INVALID_HANDLE_VALUE;

    if (request->post_data_len) {
        input.pipe = stdin_write;
        input.data = request->post_data;
        input.length = (size_t)request->post_data_len;
        stage = "start CGI stdin writer";
        writer = CreateThread(NULL, 0, feed_stdin, &input, 0, NULL);
        if (!writer) goto done;
        stdin_write = NULL; /* writer owns it now. */
    } else {
        CloseHandle(stdin_write);
        stdin_write = NULL;
    }

    stage = "ResumeThread";
    if (ResumeThread(process.hThread) == (DWORD)-1) goto done;
    started = 1;
    error = capture_child(process.hProcess, stdout_read, out);
done:
    if (!started) {
        DWORD code = GetLastError();
        logc(1, "Windows CGI %s failed: %lu (%s)\n", stage, (unsigned long)code, exe);
    }
    /* Always kill descendants, even on a successful direct CGI exit. This
       closes inherited pipe ends before joining the request-body writer. */
    if (job && assigned) TerminateJobObject(job, 1);
    if (process.hProcess && !assigned) TerminateProcess(process.hProcess, 1);
    if (job) CloseHandle(job);
    if (stdin_read) CloseHandle(stdin_read);
    if (stdin_write) CloseHandle(stdin_write);
    if (stdout_read) CloseHandle(stdout_read);
    if (stdout_write) CloseHandle(stdout_write);
    if (stderr_file != INVALID_HANDLE_VALUE) CloseHandle(stderr_file);
    if (writer) {
        InterlockedExchange(&input.stop, 1);
        CancelSynchronousIo(writer);
        if (WaitForSingleObject(writer, 2000) != WAIT_OBJECT_0) {
            /* The writer borrows this worker's stack and request buffer.
               Do not return with a live writer; this isolated worker can exit. */
            ExitProcess(1);
        }
        CloseHandle(writer);
    }
    if (process.hThread) CloseHandle(process.hThread);
    if (process.hProcess) {
        WaitForSingleObject(process.hProcess, 2000);
        CloseHandle(process.hProcess);
    }
    if (attr_initialized) DeleteProcThreadAttributeList(si.lpAttributeList);
    free(si.lpAttributeList);
    return error;
}

static int text(http_request *request, const char *value) {
    int length = (int)strlen(value);
    return socket_write(request, value, length) == length ? 0 : -1;
}

static int field(http_request *request, const char *name, const char *value) {
    return text(request, name) || text(request, ": ") ||
           text(request, value) || text(request, "\r\n") ? -1 : 0;
}

static void send_cgi(http_request *req, const corny_cgi_output *out) {
    int head = !strcmp(req->method, "HEAD");
    int no_entity = out->code == 204 || out->code == 205 || out->code == 304;
    char line[256], date[80], length[24];
    get_formated_date(date, sizeof(date));
    int n = snprintf(line, sizeof(line), "%s %s%s\r\n", req->httpv,
                     out->status, out->status[3] ? "" : " ");
    if (n <= 0 || (size_t)n >= sizeof(line) || text(req, line) ||
        field(req, "Server", "CorneliaWS/2.0") ||
        field(req, "Date", date) ||
        field(req, "Connection", req->connection) ||
        field(req, "X-Content-Type-Options", "nosniff"))
        goto failed;
    if (req->authenticated_realm && field(req, "Cache-Control", "private, no-store")) goto failed;
    for (size_t i = 0; i < out->count; ++i) {
        const corny_cgi_field *f = &out->fields[i];
        if (!f->skip && field(req, f->name, f->value)) goto failed;
    }
    if (!out->has_type && !no_entity && field(req, "Content-Type", "text/plain"))
        goto failed;
    /* Accurate HTTP framing, including HEAD, binary output and keep-alive. */
    if (out->code != 204 && out->code != 304) {
        snprintf(length, sizeof(length), "%zu", out->code == 205 ? 0 : out->body_len);
        if (field(req, "Content-Length", length)) goto failed;
    }
    if (text(req, "\r\n")) goto failed;
    if (!head && !no_entity && out->body_len &&
        socket_write(req, (const char *)out->body, (int)out->body_len) != (int)out->body_len)
        goto failed;
    return;
failed:
    strcpy(req->connection, "close"); /* Never emit a second HTTP status. */
}

void corny_win_cgi_response(http_request *request, const server_conf *conf) {
    int options = !strcmp(request->method, "OPTIONS");
    if (!options && strcmp(request->method, "GET") && strcmp(request->method, "HEAD") &&
        strcmp(request->method, "POST")) {
        corny_win_status_response(request, "405 Method Not Allowed", 1); return;
    }
    const cgi_exec *entry = mapping(conf, request->file);
    if (!entry || !corny_win_cgi_route(request, conf)) {
        corny_win_status_response(request, "403 Forbidden", 1); return;
    }

    cgi_script script;
    const char *error = resolve_script(request, conf, &script);
    if (error) {
        close_script(&script);
        corny_win_status_response(request, error, 1); return;
    }
    if (options) {
        close_script(&script);
        corny_win_send_headers(request, "204 No Content", "text/plain", 0, 1);
        return;
    }

    char *env = build_env(request, conf, &script, entry);
    if (!env) {
        close_script(&script);
        corny_win_status_response(request, "400 Bad Request", 1); return;
    }
    capture output = {0};
    error = run_cgi(request, entry, &script, env, &output);
    free(env);
    close_script(&script);
    corny_cgi_output parsed;
    if (!error && (!output.length || corny_cgi_parse(output.data, output.length, &parsed)))
        error = "502 Bad Gateway";
    if (error) {
        logc(1, "Windows CGI %s: %s\n", request->file, error);
        corny_win_status_response(request, error, 1);
    } else {
        send_cgi(request, &parsed);
    }
    free(output.data);
}
