#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "../include/http_auth.h"
#include "../include/password.h"
#include <strings.h>
#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#include <stdint.h>
#endif

int corny_auth_path_valid(const char *path) {
    if (path[0] != '/') return 0;
    const char *start = path + 1;
    for (const char *p = start;; ++p) {
        if (!*p || *p == '/') {
            size_t n = (size_t)(p-start);
            if ((!n && *p) || (n == 1 && start[0] == '.') ||
                (n == 2 && start[0] == '.' && start[1] == '.')) return 0;
            if (!*p) return 1;
            start = p+1;
        } else {
            unsigned char c = (unsigned char)*p;
            if (c < 33 || c > 126 || c == '%' || c == '\\' || c == '?' || c == '#')
                return 0;
        }
    }
}

/* Both separators are accepted in configuration, not passed through to the
 * filesystem. A single leading ./ (or .\) explicitly selects the home root. */
static int separator(char c) {
    return c == '/' || c == '\\';
}

static int file_component_valid(const char *p, size_t n) {
    if (!n || p[0] == '.' || p[n-1] == '.') return 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)p[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) return 0;
    }
    /* Reject DOS device names, even with an extension, on both platforms. */
    size_t base = 0;
    while (base < n && p[base] != '.') ++base;
    if (base == 3 && (!strncasecmp(p, "CON", 3) || !strncasecmp(p, "PRN", 3) ||
                      !strncasecmp(p, "AUX", 3) || !strncasecmp(p, "NUL", 3))) return 0;
    if (base == 4 && (!strncasecmp(p, "COM", 3) || !strncasecmp(p, "LPT", 3)) &&
        p[3] >= '0' && p[3] <= '9') return 0;
    return 1;
}

int corny_auth_file_valid(const char *file) {
    if (!file) return 0;
    size_t n = strlen(file);
    if (n < 8 || n > 127 || strcmp(file+n-7, ".passwd")) return 0;
    const char *start = file;
    if (start[0] == '.' && separator(start[1])) start += 2;
    for (const char *p = start;; ++p) {
        if (!*p || separator(*p)) {
            size_t len = (size_t)(p-start);
            if (!file_component_valid(start, len)) return 0;
            if (!*p) return len > 7;
            start = p+1;
        }
    }
}

/* Preserve the historical bare-name lookup in conf/. Explicit paths are
 * relative to CORNELIA_HOME; never fall back to another password file. */
static int password_relative(const char *file, char relative[133]) {
    if (!corny_auth_file_valid(file)) return 0;
    if (!strchr(file, '/') && !strchr(file, '\\')) {
        memcpy(relative, "conf/", 5);
        strcpy(relative+5, file); /* Validated maximum: 127 bytes. */
    } else {
        if (file[0] == '.' && separator(file[1])) file += 2;
        strcpy(relative, file);
    }
    for (char *p = relative; *p; ++p) if (*p == '\\') *p = '/';
    return 1;
}

#ifdef _WIN32
/* Pin the trusted installation root and each child directory with no write
 * or delete sharing. Reject all reparse points (including junctions), check
 * the actual opened path, then read the very same checked file handle. */
static int auth_final_path(HANDLE h, char *out, DWORD cap) {
    DWORD n = GetFinalPathNameByHandleA(h, out, cap,
                                      FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    return n && n < cap;
}

static FILE *open_password(const char *home, char *relative) {
    HANDLE dirs[128], h = INVALID_HANDLE_VALUE;
    size_t count = 0;
    FILE *stream = NULL;
    char actual[4096], candidate[4096];
    const char *path = home;
    char *part = relative;
    int is_dir = 1;
    for (;;) {
        h = CreateFileA(path, is_dir ? FILE_READ_ATTRIBUTES | FILE_LIST_DIRECTORY : GENERIC_READ,
                        FILE_SHARE_READ, NULL, OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT |
                        (is_dir ? FILE_FLAG_BACKUP_SEMANTICS : 0), NULL);
        if (h == INVALID_HANDLE_VALUE) break;
        BY_HANDLE_FILE_INFORMATION info;
        if (GetFileType(h) != FILE_TYPE_DISK ||
            !GetFileInformationByHandle(h, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != is_dir ||
            (!is_dir && info.nNumberOfLinks != 1) ||
            !auth_final_path(h, actual, sizeof(actual)) ||
            (count && _stricmp(path, actual))) break;
        if (!is_dir) {
            int fd = _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY);
            if (fd >= 0) {
                h = INVALID_HANDLE_VALUE; /* CRT now owns the handle. */
                stream = _fdopen(fd, "rb");
                if (!stream) _close(fd);
            }
            break;
        }
        if (count == sizeof(dirs)/sizeof(dirs[0])) break;
        dirs[count++] = h;
        h = INVALID_HANDLE_VALUE;
        char *slash = strchr(part, '/');
        if (slash) *slash = 0;
        size_t len = strlen(actual);
        int n = snprintf(candidate, sizeof(candidate), "%s%s%s", actual,
                         actual[len-1] == '\\' ? "" : "\\", part);
        if (n <= 0 || (size_t)n >= sizeof(candidate)) break;
        path = candidate;
        is_dir = slash != NULL;
        if (slash) part = slash+1;
    }
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    while (count) CloseHandle(dirs[--count]);
    return stream;
}
#else
/* Directory-relative opens never follow links, even if a component is
 * replaced between lookups. Nonblocking avoids hanging on a FIFO. */
static FILE *open_password(const char *home, char *relative) {
    int dir = open(home, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0) return NULL;
    char *part = relative, *slash;
    while ((slash = strchr(part, '/')) != NULL) {
        *slash = 0;
        int next = openat(dir, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(dir);
        if (next < 0) return NULL;
        dir = next;
        part = slash+1;
    }
    int fd = openat(dir, part, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    close(dir);
    if (fd < 0) return NULL;
    struct stat info;
    if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_nlink != 1) {
        close(fd);
        return NULL;
    }
    FILE *stream = fdopen(fd, "rb");
    if (!stream) close(fd);
    return stream;
}
#endif

static int password_match(const server_conf *conf, const auth_conf *realm,
                          const char *user, const char *password) {
    char relative[133];
    if (!corny_username_valid(user) || !corny_password_valid(password) ||
        !password_relative(realm->password_file, relative)) return 0;
    FILE *stream = open_password(conf->workdir, relative);
    if (!stream) return 0;
    int result = corny_password_stream(stream, user, password);
    fclose(stream);
    return result == 1;
}

int corny_auth_prefix(const char *path, const char *prefix) {
    size_t n = strlen(prefix);
    if (!n || strlen(path) < n) return 0;
#ifdef _WIN32
    if (strncasecmp(path, prefix, n)) return 0;
#else
    if (strncmp(path, prefix, n)) return 0;
#endif
    return prefix[n-1] == '/' || !path[n] || path[n] == '/';
}

const auth_conf *corny_auth_realm(const server_conf *conf, const char *path) {
    const auth_conf *best = NULL;
    for (int i = 0; i < MAX_AUTH_REALMS && conf->auth[i]; ++i) {
        const auth_conf *realm = conf->auth[i];
        if (corny_auth_prefix(path, realm->path) &&
            (!best || strlen(realm->path) > strlen(best->path))) best = realm;
    }
    return best;
}

static int value(char c) {
    if (c >= 'A' && c <= 'Z') return c-'A';
    if (c >= 'a' && c <= 'z') return c-'a'+26;
    if (c >= '0' && c <= '9') return c-'0'+52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int basic(const http_request *req, char *out, size_t cap) {
    const char *token = NULL;
    for (int i = 0; i < req->headers_len; ++i) {
        if (!strncasecmp(req->headers[i], "Authorization=", 14)) {
            if (token) return -1;
            token = req->headers[i]+14;
        }
    }
    if (!token || strncasecmp(token, "Basic ", 6)) return -1;
    token += 6;
    size_t n = strlen(token), written = 0;
    if (!n || n%4 || n > ((cap+2)/3)*4) return -1;
    for (size_t i = 0; i < n; i += 4) {
        int a = value(token[i]), b = value(token[i+1]);
        int c = value(token[i+2]), d = value(token[i+3]);
        int pad = token[i+2] == '=' ? 2 : token[i+3] == '=' ? 1 : 0;
        if (a < 0 || b < 0 || (pad == 2 && token[i+3] != '=') ||
            (pad && i+4 != n) || (pad < 2 && c < 0) || (!pad && d < 0) ||
            (pad == 2 && (b&15)) || (pad == 1 && (c&3)) ||
            written+3-(size_t)pad >= cap) return -1;
        out[written++] = (char)((a<<2)|(b>>4));
        if (pad < 2) out[written++] = (char)((b<<4)|(c>>2));
        if (!pad) out[written++] = (char)((c<<6)|d);
    }
    if (memchr(out, 0, written)) return -1;
    out[written] = 0;
    return 0;
}

static int deny(http_request *req, const auth_conf *challenge) {
    char header[512], auth[192] = "";
    if (challenge) snprintf(auth, sizeof(auth), "WWW-Authenticate: Basic realm=\"%s\"\r\n",
                             challenge->realm);
    strcpy(req->connection, "close");
    int n = snprintf(header, sizeof(header),
        "%s %s\r\n%sConnection: close\r\nCache-Control: no-store\r\n"
        "Content-Length: 0\r\n\r\n", req->httpv,
        challenge ? "401 Unauthorized" : "403 Forbidden", auth);
    if (n > 0 && (size_t)n < sizeof(header)) (void)socket_write(req, header, n);
    return 1;
}

static int reserved(const char *path) {
#ifdef _WIN32
    return corny_auth_prefix(path, "/admin") || corny_auth_prefix(path, "/rest") ||
           corny_auth_prefix(path, "/uploads");
#else
    (void)path;
    return 0;
#endif
}

int corny_auth_request(http_request *req, const server_conf *conf, const char *path) {
    const auth_conf *realm = corny_auth_realm(conf, path);
    if (!realm) return reserved(path) ? deny(req, NULL) : 0;
    if (!req->cSSL && strncmp(req->clientIP, "127.", 4)) return deny(req, NULL);
    if (req->authenticated_realm == realm) return 0;
    /* Route rewrites must not switch between protected realms. */
    if (req->authenticated_realm) return deny(req, NULL);
    char decoded[CORNY_USER_MAX+CORNY_PASSWORD_MAX+2] = {0};
    int okay = 0;
    if (!basic(req, decoded, sizeof(decoded))) {
        char *colon = strchr(decoded, ':');
        if (colon) {
            *colon++ = 0;
            if (password_match(conf, realm, decoded, colon)) {
                strcpy(req->authenticated_user, decoded);
                req->authenticated_realm = realm;
                okay = 1;
            }
        }
    }
    corny_secret_clear(decoded, sizeof(decoded));
    return okay ? 0 : deny(req, realm);
}

int corny_auth_canonical(const http_request *req, const server_conf *conf,
                         const char *path) {
    const auth_conf *realm = corny_auth_realm(conf, path);
    return realm ? req->authenticated_realm == realm : !reserved(path);
}
