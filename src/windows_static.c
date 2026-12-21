/* First native Windows milestone: local, read-only static HTTP/HTTPS.
 * The HTTP line/header parser and socket_read/socket_write live in webs.c.
 * Windows file names and final-path validation belong here, not in Linux CGI.
 */
#include "../include/platform_win.h"
#include "../include/misc.h"
#include <stdint.h>
#include <inttypes.h>

#define WIN_PATH_CAP 4096

static int safe_component(const char *name, size_t n) {
    if (!n || n > 255 || name[0] == '.' || name[n-1] == '.' || name[n-1] == ' ')
        return 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return 0;
    }
    /* Reject DOS device names, even when followed by an extension. */
    size_t base = 0;
    while (base < n && name[base] != '.') ++base;
    if ((base == 3 && (!_strnicmp(name, "CON", 3) || !_strnicmp(name, "PRN", 3) ||
                       !_strnicmp(name, "AUX", 3) || !_strnicmp(name, "NUL", 3))) ||
        (base == 4 && (!_strnicmp(name, "COM", 3) || !_strnicmp(name, "LPT", 3)) &&
                       name[3] >= '0' && name[3] <= '9'))
        return 0;
    return 1;
}

/* This milestone deliberately accepts only literal, ASCII URL path names.
 * No percent decoding, alternate streams, backslashes, dot segments or
 * Windows device aliases. The raw query string is retained for CGI. */
int corny_win_parse_target(const char *target, http_request *request) {
    if (target[0] != '/') return -1;
    const char *query = strchr(target, '?');
    if (query) {
        size_t qlen = strlen(query + 1);
        if (qlen >= sizeof(request->query_string)) return -1;
        for (size_t i = 0; i < qlen; ++i) {
            unsigned char c = (unsigned char)query[1+i];
            if (c < 32 || c == 127) return -1;
        }
        memcpy(request->query_string, query + 1, qlen + 1);
    }
    size_t n = query ? (size_t)(query - target) : strlen(target);
    if (!n || n >= sizeof(request->path)) return -1;
    size_t last_slash = 0, start = 1;
    for (size_t i = 1; i <= n; ++i) {
        if (i == n || target[i] == '/') {
            if (i == n && start == n) break; /* permitted trailing slash */
            if (!safe_component(target + start, i - start)) return -1;
            if (i < n) { last_slash = i; start = i + 1; }
        }
    }
    size_t file_len = n - last_slash - 1;
    if (file_len >= sizeof(request->file)) return -1;
    memcpy(request->path, target, last_slash + 1);
    request->path[last_slash + 1] = '\0';
    memcpy(request->file, target + last_slash + 1, file_len);
    request->file[file_len] = '\0';
    return 0;
}

int corny_win_protected_path(const char *uri, const server_conf *conf, int cgi) {
    static const char *blocked[] = {"/admin", "/rest", "/cgi-bin", NULL};
    for (int i = 0; blocked[i]; ++i) {
        if (cgi && !_stricmp(blocked[i], "/cgi-bin")) continue;
        size_t n = strlen(blocked[i]);
        if (!_strnicmp(uri, blocked[i], n) && (!uri[n] || uri[n] == '/')) return 1;
    }
    for (int i = 0; i < MAX_AUTH_REALMS && conf->auth[i]; ++i) {
        const char *path = conf->auth[i]->path;
        size_t n = strlen(path);
        /* Empty/invalid auth path must not silently expose files. */
        if (!n || path[0] != '/' || !_strnicmp(uri, path, n)) return 1;
    }
    return 0;
}

static const char *mime_type(const char *path) {
    static const struct { const char *extension, *type; } types[] = {
        {".html", "text/html; charset=utf-8"}, {".htm", "text/html; charset=utf-8"},
        {".css", "text/css"}, {".js", "text/javascript"}, {".mjs", "text/javascript"},
        {".json", "application/json"}, {".txt", "text/plain; charset=utf-8"},
        {".png", "image/png"}, {".jpg", "image/jpeg"}, {".jpeg", "image/jpeg"},
        {".gif", "image/gif"}, {".ico", "image/x-icon"}, {".svg", "image/svg+xml"},
        {".webp", "image/webp"}, {".woff", "font/woff"}, {".woff2", "font/woff2"},
        {".pdf", "application/pdf"}, {".mp3", "audio/mpeg"}, {".mp4", "video/mp4"},
        {".csv", "text/csv"}, {".zip", "application/zip"}, {NULL, NULL}
    };
    const char *ext = strrchr(path, '.');
    if (!ext) return NULL;
    for (int i = 0; types[i].extension; ++i)
        if (!_stricmp(ext, types[i].extension)) return types[i].type;
    return NULL; /* Never serve CGI/script or password source as a static file. */
}

int corny_win_send_headers(http_request *request, const char *status,
                          const char *type, uint64_t size, int cgi) {
    char date[80], header[768], length[64] = "";
    get_formated_date(date, sizeof(date));
    /* HTTP forbids Content-Length on a 204 response. */
    if (strncmp(status, "204 ", 4))
        snprintf(length, sizeof(length), "Content-Length: %" PRIu64 "\r\n", size);
    int n = snprintf(header, sizeof(header),
        "%s %s\r\nServer: CorneliaWS/2.0\r\nDate: %s\r\n"
        "Allow: %s\r\nContent-Type: %s\r\n"
        "%sConnection: %s\r\n"
        "X-Content-Type-Options: nosniff\r\n\r\n",
        !strcmp(request->httpv, "HTTP/1.0") ? "HTTP/1.0" : "HTTP/1.1",
        status, date, cgi ? "GET, HEAD, POST, OPTIONS" : "GET, HEAD, OPTIONS",
        type, length, request->connection);
    if (n <= 0 || (size_t)n >= sizeof(header) ||
        socket_write(request, header, n) != n) {
        strcpy(request->connection, "close"); return -1;
    }
    return 0;
}

void corny_win_status_response(http_request *request, const char *status, int cgi) {
    char body[100];
    int n = snprintf(body, sizeof(body), "%s\n", status);
    strcpy(request->connection, "close");
    if (n > 0 && (size_t)n < sizeof(body) &&
        !corny_win_send_headers(request, status, "text/plain; charset=utf-8", (uint64_t)n, cgi) &&
        strcmp(request->method, "HEAD"))
        socket_write(request, body, n);
}

static int final_path(HANDLE h, char *buffer, DWORD size) {
    DWORD n = GetFinalPathNameByHandleA(h, buffer, size, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    return n && n < size ? 0 : -1;
}

static HANDLE open_static(const server_conf *conf, const char *uri,
                          char *resolved, const char **status) {
    char candidate[WIN_PATH_CAP], root[WIN_PATH_CAP], actual[WIN_PATH_CAP];
    HANDLE file = INVALID_HANDLE_VALUE;
    HANDLE root_handle = CreateFileA(conf->www_root, FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    *status = "403 Forbidden";
    if (root_handle == INVALID_HANDLE_VALUE) return file;
    if (final_path(root_handle, root, sizeof(root))) goto done;

    int n = snprintf(candidate, sizeof(candidate), "%s%s", conf->www_root, uri);
    if (n < 0 || (size_t)n >= sizeof(candidate)) goto done;
    int directory_uri = uri[strlen(uri)-1] == '/';
    DWORD attrs = directory_uri ? FILE_ATTRIBUTE_DIRECTORY : GetFileAttributesA(candidate);
    *status = "404 Not Found";
    if (attrs == INVALID_FILE_ATTRIBUTES) goto done;
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
        /* Only the configured first static default page (normally index.html). */
        const char *page = conf->default_page;
        size_t page_len = strcspn(page, ",");
        if (!safe_component(page, page_len)) { *status = "403 Forbidden"; goto done; }
        n = snprintf(candidate, sizeof(candidate), "%s%s%s%.*s",
                     conf->www_root, uri, uri[strlen(uri)-1] == '/' ? "" : "/",
                     (int)page_len, page);
        if (n < 0 || (size_t)n >= sizeof(candidate)) goto done;
    }

    /* Read through the very same handle that was validated. No second open. */
    file = CreateFileA(candidate, GENERIC_READ, FILE_SHARE_READ, NULL,
                       OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) goto done;
    *status = "403 Forbidden";
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN |
                                  FILE_ATTRIBUTE_SYSTEM)) ||
        final_path(file, actual, sizeof(actual))) goto reject;

    /* NTFS aliases/junctions/symlinks must not escape the document root.
       Check auth and file type again on the canonical Windows path. */
    size_t root_len = strlen(root);
    while (root_len && root[root_len - 1] == '\\') root[--root_len] = '\0';
    if (_strnicmp(root, actual, root_len) || actual[root_len] != '\\') goto reject;
    size_t path_len = strlen(actual + root_len);
    if (!path_len || path_len >= WIN_PATH_CAP) goto reject;
    for (size_t i = 0; i <= path_len; ++i)
        resolved[i] = actual[root_len+i] == '\\' ? '/' : actual[root_len+i];

    /* Do not permit a short file name to alias a disallowed extension or
       a sensitive path. Hard links are denied as well. */
    http_request canonical = {0};
    if (info.nNumberOfLinks != 1 || corny_win_parse_target(resolved, &canonical) ||
        corny_win_protected_path(resolved, conf, 0) || !mime_type(candidate) ||
        !mime_type(resolved) || corny_win_cgi_extension(conf, candidate) ||
        corny_win_cgi_extension(conf, resolved)) goto reject;
    goto done;

reject:
    CloseHandle(file);
    file = INVALID_HANDLE_VALUE;
done:
    CloseHandle(root_handle);
    return file;
}

void corny_win_static_response(http_request *request, const server_conf *conf) {
    char uri[WIN_PATH_CAP], resolved[WIN_PATH_CAP];
    int n = snprintf(uri, sizeof(uri), "%s%s", request->path, request->file);
    if (n < 0 || (size_t)n >= sizeof(uri) || corny_win_protected_path(uri, conf, 0)) {
        corny_win_status_response(request, "403 Forbidden", 0); return;
    }
    if (!strcmp(request->method, "OPTIONS")) {
        corny_win_send_headers(request, "204 No Content", "text/plain", 0, 0); return;
    }
    if (strcmp(request->method, "GET") && strcmp(request->method, "HEAD")) {
        corny_win_status_response(request, "405 Method Not Allowed", 0); return;
    }

    const char *error;
    HANDLE file = open_static(conf, uri, resolved, &error);
    if (file == INVALID_HANDLE_VALUE) { corny_win_status_response(request, error, 0); return; }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0) {
        CloseHandle(file);
        corny_win_status_response(request, "500 Internal Server Error", 0);
        return;
    }
    uint64_t remaining = (uint64_t)size.QuadPart;
    if (!corny_win_send_headers(request, "200 OK", mime_type(resolved), remaining, 0) &&
        strcmp(request->method, "HEAD")) {
        char buffer[16384];
        while (remaining) {
            DWORD read_count = 0;
            DWORD wanted = remaining < sizeof(buffer) ? (DWORD)remaining : sizeof(buffer);
            if (!ReadFile(file, buffer, wanted, &read_count, NULL) || !read_count ||
                socket_write(request, buffer, (int)read_count) != (int)read_count) {
                strcpy(request->connection, "close");
                break;
            }
            remaining -= read_count;
        }
    }
    CloseHandle(file);
}
