#include "../include/http_auth.h"
#include "../include/password.h"
#include <strings.h>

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

int corny_auth_file_valid(const char *file) {
    size_t n = strlen(file);
    if (n < 8 || n > 127 || file[0] == '.' || strcmp(file+n-7, ".passwd"))
        return 0;
    for (; *file; ++file) {
        unsigned char c = (unsigned char)*file;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) return 0;
    }
    return 1;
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
    char file[4096];
    int okay = 0;
    if (!basic(req, decoded, sizeof(decoded))) {
        char *colon = strchr(decoded, ':');
        if (colon) {
            *colon++ = 0;
            int n = snprintf(file, sizeof(file), "%s/conf/%s", conf->workdir,
                             realm->password_file);
            if (n > 0 && (size_t)n < sizeof(file) &&
                corny_password_file(file, decoded, colon) == 1) {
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
