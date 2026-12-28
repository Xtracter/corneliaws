/* First native Windows milestone: local, read-only static HTTP/HTTPS.
 * The HTTP line/header parser and socket_read/socket_write live in webs.c.
 * Windows file names and final-path validation belong here, not in Linux CGI.
 */
#include "../include/platform_win.h"
#include "../include/http_auth.h"
#include "../include/misc.h"
#include <stdint.h>
#include <inttypes.h>
#include <stdlib.h>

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
        "X-Content-Type-Options: nosniff\r\n%s\r\n",
        !strcmp(request->httpv, "HTTP/1.0") ? "HTTP/1.0" : "HTTP/1.1",
        status, date, cgi ? "GET, HEAD, POST, OPTIONS" : "GET, HEAD, OPTIONS",
        type, length, request->connection,
        request->authenticated_realm ? "Cache-Control: private, no-store\r\n" : "");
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

/* Bound both rendered output and the amount of enumeration work. */
#define LISTING_LIMIT (1024U * 1024U)
#define LISTING_MAX_ENTRIES 20000U

typedef struct {
    char *data;
    size_t len, cap;
} listing_page;

static int listing_append(listing_page *page, const char *text, size_t n) {
    if (n > LISTING_LIMIT - page->len) return -1;
    size_t needed = page->len + n + 1;
    if (needed > page->cap) {
        size_t cap = page->cap ? page->cap : 4096;
        while (cap < needed) cap *= 2;
        if (cap > LISTING_LIMIT + 1) cap = LISTING_LIMIT + 1;
        char *data = realloc(page->data, cap);
        if (!data) return -1;
        page->data = data;
        page->cap = cap;
    }
    memcpy(page->data + page->len, text, n);
    page->len += n;
    page->data[page->len] = '\0';
    return 0;
}

static int listing_text(listing_page *page, const char *text) {
    return listing_append(page, text, strlen(text));
}

static int listing_html(listing_page *page, const char *text) {
    for (; *text; ++text) {
        const char *replacement = NULL;
        switch (*text) {
            case '&': replacement = "&amp;"; break;
            case '<': replacement = "&lt;"; break;
            case '>': replacement = "&gt;"; break;
            case '"': replacement = "&quot;"; break;
            case '\'': replacement = "&#39;"; break;
        }
        if (replacement ? listing_text(page, replacement) :
                          listing_append(page, text, 1)) return -1;
    }
    return 0;
}

static int listing_visible(const http_request *request, const server_conf *conf,
                           const char *uri) {
    return !corny_auth_prefix(uri, "/cgi-bin") &&
           !corny_auth_prefix(uri, "/uploads") &&
           corny_auth_canonical(request, conf, uri);
}

static const char *open_error(void) {
    DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ?
        "404 Not Found" : "403 Forbidden";
}

#define LISTING_BAD_ATTRIBUTES (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | \
                                FILE_ATTRIBUTE_REPARSE_POINT)

/* Pin the configured root and each directory component, reject reparse
   points and require an exact canonical path (case-insensitive on Windows).
   FindFirstFile uses the resulting canonical path while these handles live. */
static const char *pin_listing_directory(const server_conf *conf, const char *uri,
                                         HANDLE *pins, size_t capacity,
                                         size_t *count, char *directory) {
    const char *p = uri + 1;
    const char *candidate = conf->www_root;
    char next[WIN_PATH_CAP], actual[WIN_PATH_CAP];
    for (;;) {
        if (*count == capacity) return "403 Forbidden";
        HANDLE h = CreateFileA(candidate, FILE_READ_ATTRIBUTES | FILE_LIST_DIRECTORY,
            FILE_SHARE_READ, NULL, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (h == INVALID_HANDLE_VALUE) return open_error();
        pins[(*count)++] = h;
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle(h, &info) ||
            !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (info.dwFileAttributes & LISTING_BAD_ATTRIBUTES) ||
            final_path(h, actual, sizeof(actual)) ||
            (*count > 1 && _stricmp(candidate, actual)))
            return "403 Forbidden";
        size_t len = strlen(actual);
        while (len && actual[len-1] == '\\') actual[--len] = '\0';
        if (!len) return "403 Forbidden";
        if (!*p) {
            strcpy(directory, actual);
            return NULL;
        }

        const char *slash = strchr(p, '/');
        size_t n = slash ? (size_t)(slash-p) : strlen(p);
        if (!safe_component(p, n) || len + 1 + n >= sizeof(next))
            return "403 Forbidden";
        memcpy(next, actual, len);
        next[len] = '\\';
        memcpy(next+len+1, p, n);
        next[len+1+n] = '\0';
        candidate = next;
        p += n + (slash != NULL);
    }
}

/* Only show authorized, routable names. Check the individual entry without
   following a reparse point; exclude hardlinked files and short-name aliases,
   and require read access, just like the static/CGI handlers. */
static int listing_entry_visible(const http_request *request, const server_conf *conf,
                                 const char *directory, const char *uri,
                                 const char *name, int is_dir) {
    http_request target = {0};
    if (!listing_visible(request, conf, uri) ||
        corny_win_parse_target(uri, &target)) return 0;
    if (!is_dir && !corny_win_cgi_route(&target, conf) &&
        (!mime_type(name) || corny_win_cgi_extension(conf, name))) return 0;

    char candidate[WIN_PATH_CAP], actual[WIN_PATH_CAP];
    int n = snprintf(candidate, sizeof(candidate), "%s\\%s", directory, name);
    if (n <= 0 || (size_t)n >= sizeof(candidate)) return 0;
    DWORD access = is_dir ? FILE_READ_ATTRIBUTES | FILE_LIST_DIRECTORY : GENERIC_READ;
    DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT |
                  (is_dir ? FILE_FLAG_BACKUP_SEMANTICS : 0);
    HANDLE h = CreateFileA(candidate, access, FILE_SHARE_READ,
        NULL, OPEN_EXISTING, flags, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION info;
    int visible = GetFileType(h) == FILE_TYPE_DISK &&
        GetFileInformationByHandle(h, &info) &&
        !!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == !!is_dir &&
        !(info.dwFileAttributes & LISTING_BAD_ATTRIBUTES) &&
        (is_dir || info.nNumberOfLinks == 1) &&
        !final_path(h, actual, sizeof(actual)) && !_stricmp(candidate, actual);
    CloseHandle(h);
    return visible;
}

static int listing_link(listing_page *page, const char *uri,
                        const char *name, const char *icon, int is_dir) {
    return listing_text(page, "<a href=\"") || listing_html(page, uri) ||
           listing_text(page, "\"><img src=\"/res/") || listing_text(page, icon) ||
           listing_text(page, "\" alt=\"\"> ") || listing_html(page, name) ||
           (is_dir && listing_text(page, "/")) ||
           listing_text(page, "</a><br>") ? -1 : 0;
}

static int listing_pass(listing_page *page, const http_request *request,
                        const server_conf *conf, const char *directory,
                        const char *base, int directories) {
    char search[WIN_PATH_CAP], uri[WIN_PATH_CAP];
    int n = snprintf(search, sizeof(search), "%s\\*", directory);
    if (n <= 0 || (size_t)n >= sizeof(search)) return -1;
    WIN32_FIND_DATAA entry;
    HANDLE search_handle = FindFirstFileA(search, &entry);
    if (search_handle == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    int failed = 0;
    size_t scanned = 0;
    do {
        if (++scanned > LISTING_MAX_ENTRIES) { failed = 1; break; }
        const char *name = entry.cFileName;
        int is_dir = !!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        if (is_dir != directories || (entry.dwFileAttributes & LISTING_BAD_ATTRIBUTES) ||
            !safe_component(name, strlen(name))) continue;
        n = snprintf(uri, sizeof(uri), "%s%s%s", base, name, is_dir ? "/" : "");
        if (n <= 0 || (size_t)n >= sizeof(uri)) continue;
        if (!listing_entry_visible(request, conf, directory, uri, name, is_dir))
            continue;
        if (listing_link(page, uri, name, is_dir ? "folder.gif" :
                         (mime_type(name) ? "text.gif" : "unknown.gif"), is_dir)) {
            failed = 1; break;
        }
    } while (FindNextFileA(search_handle, &entry));
    if (!failed && GetLastError() != ERROR_NO_MORE_FILES) failed = 1;
    FindClose(search_handle);
    return failed ? -1 : 0;
}

static void send_directory_listing(http_request *request, const server_conf *conf,
                                   const char *uri) {
    char base[WIN_PATH_CAP], directory[WIN_PATH_CAP];
    size_t len = strlen(uri);
    int n = snprintf(base, sizeof(base), "%s%s", uri,
                     uri[len-1] == '/' ? "" : "/");
    if (n <= 0 || (size_t)n >= sizeof(base) ||
        !listing_visible(request, conf, base)) {
        corny_win_status_response(request, "403 Forbidden", 0); return;
    }
    size_t capacity = len/2 + 2, count = 0;
    HANDLE *pins = malloc(capacity * sizeof(*pins));
    if (!pins) {
        corny_win_status_response(request, "500 Internal Server Error", 0); return;
    }
    const char *error = pin_listing_directory(conf, uri, pins, capacity, &count, directory);
    listing_page page = {0};
    if (!error) {
        int failed = listing_text(&page, "<!doctype html><html><head><meta charset=\"utf-8\">"
            "<title>Index of ") || listing_html(&page, base) ||
            listing_text(&page, "</title></head><body><h1>Index of ") ||
            listing_html(&page, base) || listing_text(&page, "</h1>");
        if (!failed && strcmp(base, "/")) {
            char parent[WIN_PATH_CAP];
            strcpy(parent, base);
            parent[strlen(parent)-1] = '\0';
            char *slash = strrchr(parent, '/');
            slash[1] = '\0';
            if (listing_visible(request, conf, parent))
                failed = listing_link(&page, parent, "..", "back.gif", 0);
        }
        /* Directory-first order, independent of filesystem enumeration order. */
        if (!failed)
            failed = listing_pass(&page, request, conf, directory, base, 1) ||
                     listing_pass(&page, request, conf, directory, base, 0) ||
                     listing_text(&page, "</body></html>");
        if (failed) error = "500 Internal Server Error";
    }
    while (count) CloseHandle(pins[--count]);
    free(pins);
    if (error) {
        free(page.data);
        corny_win_status_response(request, error, 0); return;
    }
    if (!corny_win_send_headers(request, "200 OK", "text/html; charset=utf-8",
                                (uint64_t)page.len, 0) &&
        strcmp(request->method, "HEAD") &&
        socket_write(request, page.data, (int)page.len) != (int)page.len)
        strcpy(request->connection, "close");
    free(page.data);
}

static HANDLE open_static(const http_request *request, const server_conf *conf, const char *uri,
                          char *resolved, const char **status, int *list_directory) {
    *list_directory = 0;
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
    /* Windows directory opens use the path without the URL's trailing slash. */
    if (directory_uri) candidate[n-1] = '\0';
    DWORD attrs = GetFileAttributesA(candidate);
    if (attrs == INVALID_FILE_ATTRIBUTES) { *status = open_error(); goto done; }
    if (directory_uri && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        *status = "404 Not Found"; goto done;
    }
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
        /* Only the configured first static default page (normally index.html). */
        const char *page = conf->default_page;
        size_t page_len = strcspn(page, ",");
        if (!safe_component(page, page_len)) { *status = "403 Forbidden"; goto done; }
        n = snprintf(candidate, sizeof(candidate), "%s%s%s%.*s",
                     conf->www_root, uri, uri[strlen(uri)-1] == '/' ? "" : "/",
                     (int)page_len, page);
        if (n < 0 || (size_t)n >= sizeof(candidate)) goto done;
        /* Fall back only if the default page is missing, never if it is
           present but forbidden, unreadable, a link, or a CGI mapping. */
        if (GetFileAttributesA(candidate) == INVALID_FILE_ATTRIBUTES) {
            const char *reason = open_error();
            *status = "403 Forbidden";
            if (!strcmp(reason, "404 Not Found") &&
                !strcmp(conf->allow_dir_listing, "yes")) *list_directory = 1;
            goto done;
        }
    }

    /* Read through the very same handle that was validated. No second open. */
    file = CreateFileA(candidate, GENERIC_READ, FILE_SHARE_READ, NULL,
                       OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) { *status = open_error(); goto done; }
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
        (corny_auth_prefix(resolved, "/cgi-bin") || corny_auth_prefix(resolved, "/uploads") || !corny_auth_canonical(request, conf, resolved)) || !mime_type(candidate) ||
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
    if (n < 0 || (size_t)n >= sizeof(uri) || (corny_auth_prefix(uri, "/cgi-bin") || corny_auth_prefix(uri, "/uploads"))) {
        corny_win_status_response(request, "403 Forbidden", 0); return;
    }
    if (!strcmp(request->method, "OPTIONS")) {
        corny_win_send_headers(request, "204 No Content", "text/plain", 0, 0); return;
    }
    if (strcmp(request->method, "GET") && strcmp(request->method, "HEAD")) {
        corny_win_status_response(request, "405 Method Not Allowed", 0); return;
    }

    const char *error;
    int list_directory;
    HANDLE file = open_static(request, conf, uri, resolved, &error, &list_directory);
    if (file == INVALID_HANDLE_VALUE) {
        if (list_directory) send_directory_listing(request, conf, uri);
        else corny_win_status_response(request, error, 0);
        return;
    }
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
