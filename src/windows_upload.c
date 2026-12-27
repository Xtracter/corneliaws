/*
 * Preview 4: local, authenticated HTTPS file store. No access to www or CGI
 * through this route. Accept one simple filename and publish new files only.
 * Directory and file handles are validated and retained for the operation.
 */
#include "../include/platform_win.h"
#include "../include/http_auth.h"
#include "../include/misc.h"
#include <bcrypt.h>
#include <stddef.h>
#include <inttypes.h>
#include <wchar.h>

#define UPLOAD_DIR "uploads"
#define UPLOAD_ROUTE "/uploads/"
#define UPLOAD_LIMIT (8U * 1024U * 1024U)
#define NAME_LIMIT 100
#define PATH_CAP 4096

typedef struct {
    HANDLE home, root;
    char path[PATH_CAP];
} upload_root;

static int name_ok(const server_conf *conf, const char *name) {
    size_t n = strlen(name);
    if (!n || n > NAME_LIMIT || name[0] == '.' || name[n-1] == '.') return 0;
    const char *dot = strchr(name, '.');
    if (!dot || dot == name || strchr(dot+1, '.')) return 0;
    for (const char *p = name; *p; ++p) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'))
            return 0;
    }
    static const char *const types[] = {
        ".txt", ".csv", ".json", ".pdf", ".png", ".jpg", ".jpeg",
        ".zip", ".bin", NULL
    };
    for (int i = 0; types[i]; ++i)
        if (!_stricmp(dot, types[i])) return !corny_win_cgi_extension(conf, name);
    return 0;
}

static int final_dos(HANDLE h, char *out, size_t cap) {
    char path[PATH_CAP];
    DWORD n = GetFinalPathNameByHandleA(h, path, sizeof(path),
                                      FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!n || n >= sizeof(path) || strncmp(path, "\\\\?\\", 4) ||
        n < 7 || path[5] != ':' || path[6] != '\\' || n-4 >= cap ||
        n-4 >= MAX_PATH) return -1;
    memcpy(out, path+4, n-4+1);
    while (strlen(out) > 3 && out[strlen(out)-1] == '\\')
        out[strlen(out)-1] = 0;
    return 0;
}

static int child_path(char *out, size_t cap, const char *dir, const char *name) {
    size_t len = strlen(dir);
    int n = snprintf(out, cap, "%s%s%s", dir,
                     len && dir[len-1] == '\\' ? "" : "\\", name);
    return n > 0 && (size_t)n < cap && n < MAX_PATH ? 0 : -1;
}

static int ancestor(const char *a, const char *b) {
    size_t n = strlen(a);
    return n && strlen(b) >= n && !_strnicmp(a, b, n) &&
        (a[n-1] == '\\' || b[n] == 0 || b[n] == '\\');
}

static int overlap(const char *a, const char *b) {
    return ancestor(a,b) || ancestor(b,a);
}

static HANDLE directory(const char *path, int no_reparse, DWORD extra_access) {
    return CreateFileA(path, FILE_READ_ATTRIBUTES | FILE_LIST_DIRECTORY | FILE_TRAVERSE | extra_access,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | (no_reparse ? FILE_FLAG_OPEN_REPARSE_POINT : 0), NULL);
}

static int valid_directory(HANDLE h, int no_reparse) {
    BY_HANDLE_FILE_INFORMATION info;
    return h != INVALID_HANDLE_VALUE && GetFileType(h) == FILE_TYPE_DISK &&
        GetFileInformationByHandle(h,&info) &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        (!no_reparse || !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT |
                                                  FILE_ATTRIBUTE_HIDDEN |
                                                  FILE_ATTRIBUTE_SYSTEM)));
}

static void close_root(upload_root *r) {
    if (r->root != INVALID_HANDLE_VALUE) CloseHandle(r->root);
    if (r->home != INVALID_HANDLE_VALUE) CloseHandle(r->home);
    r->root = r->home = INVALID_HANDLE_VALUE;
}

/* Return 0=valid, 1=missing, -1=unsafe or inaccessible. Hold both handles
 * without FILE_SHARE_DELETE so our trusted local home/store cannot be renamed
 * during the operation. Configuration and parent dirs are trusted input. */
static int open_root(const server_conf *conf, upload_root *r) {
    r->home = r->root = INVALID_HANDLE_VALUE;
    char home[PATH_CAP], expected[PATH_CAP], other[PATH_CAP];
    r->home = directory(conf->workdir, 1, 0);
    if (!valid_directory(r->home, 1) || final_dos(r->home, home, sizeof(home)) ||
        child_path(expected, sizeof(expected), home, UPLOAD_DIR)) goto invalid;
    r->root = directory(expected, 1, !strcmp(conf->allow_put, "yes") ? FILE_ADD_FILE : 0);
    if (r->root == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        close_root(r);
        return (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) ? 1 : -1;
    }
    if (!valid_directory(r->root, 1) || final_dos(r->root, r->path, sizeof(r->path)) ||
        _stricmp(r->path, expected)) goto invalid;
    /* Require local NTFS: stable hardlink count, handle-based file rename,
       and explicit reparse checks. Never write to UNC/network drives. */
    char drive[4] = {r->path[0], ':', '\\', 0};
    WCHAR fs[32];
    if (GetDriveTypeA(drive) != DRIVE_FIXED ||
        !GetVolumeInformationByHandleW(r->root, NULL, 0, NULL, NULL, NULL, fs, 32) ||
        wcscmp(fs, L"NTFS")) goto invalid;

    const char *roots[] = {conf->www_root, conf->exec_c[0] ? conf->cgi_bin : NULL};
    for (int i = 0; i < 2; ++i) {
        if (!roots[i]) continue;
        /* Require configured serving roots to exist, be real directories, and
           not overlap the store. A junction to the store is also rejected. */
        HANDLE h = directory(roots[i], 0, 0);
        if (!valid_directory(h, 0)) {
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
            goto invalid;
        }
        int bad = final_dos(h, other, sizeof(other)) || overlap(r->path, other);
        CloseHandle(h);
        if (bad) goto invalid;
    }
    return 0;
invalid:
    close_root(r);
    return -1;
}

static const auth_conf *upload_realm(const server_conf *conf) {
    const auth_conf *realm = corny_auth_realm(conf, "/uploads");
    return realm && !_stricmp(realm->path, "/uploads") ? realm : NULL;
}

int corny_win_upload_route(const http_request *req) {
    return corny_auth_prefix(req->auth_target, "/uploads");
}

int corny_win_upload_gate(const http_request *req, const server_conf *conf) {
    const auth_conf *realm = upload_realm(conf);
    /* Never issue a Basic challenge for the store over plaintext HTTP.
       Nested realms may not accidentally replace the dedicated upload realm. */
    return req->cSSL && realm && corny_auth_realm(conf, req->auth_target) == realm;
}

static int can_put(const server_conf *conf) { return !strcmp(conf->allow_put, "yes"); }
static int can_delete(const server_conf *conf) { return !strcmp(conf->allow_delete, "yes"); }

int corny_win_upload_config(const server_conf *conf) {
    int writes = can_put(conf) || can_delete(conf);
    if (writes && (!upload_realm(conf) || !conf->max_post_data)) {
        fprintf(stderr, "Windows writes need an exact /uploads auth realm and positive max_post_data.\n");
        return -1;
    }
    /* Preserve prior static/CGI behavior when the optional store is absent
       and both write flags are disabled. Existing stores are still checked. */
    if (!writes && GetFileAttributesA(UPLOAD_DIR) == INVALID_FILE_ATTRIBUTES) {
        DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return 0;
    }
    upload_root root;
    int result = open_root(conf, &root);
    if (!result) close_root(&root);
    if (result < 0 || (writes && result != 0)) {
        fprintf(stderr, "Upload store must be a real local NTFS uploads directory under CORNELIA_HOME,\n"
                        "separate from existing www and CGI roots. Create it before enabling writes.\n");
        return -1;
    }
    return 0;
}

static int header_count(const http_request *req, const char *key, const char **value) {
    size_t n = strlen(key);
    int count = 0;
    *value = NULL;
    for (int i = 0; i < req->headers_len; ++i)
        if (!_strnicmp(req->headers[i], key, n) && req->headers[i][n] == '=') {
            *value = req->headers[i]+n+1;
            ++count;
        }
    return count;
}

/* Both operations require explicit non-browser write intent. There is no
 * CORS and no browser write API in this preview. */
static int write_intent(const http_request *req) {
    const char *value;
    if (header_count(req, "Origin", &value) || header_count(req, "Sec-Fetch-Site", &value))
        return 0;
    return header_count(req, "X-Cornelia-Write", &value) == 1 && !strcmp(value, "1");
}

static const char *allow(const server_conf *conf) {
    return can_put(conf) ? (can_delete(conf) ? "GET, HEAD, OPTIONS, PUT, DELETE"
                                           : "GET, HEAD, OPTIONS, PUT")
                         : (can_delete(conf) ? "GET, HEAD, OPTIONS, DELETE"
                                           : "GET, HEAD, OPTIONS");
}

static int respond(http_request *req, const server_conf *conf, const char *status,
                   uint64_t size, const char *download, const char *location) {
    char header[1024], length[64] = "", attachment[180] = "", loc[180] = "";
    strcpy(req->connection, "close"); /* The store is intentionally close-only. */
    if (strncmp(status,"204 ",4))
        snprintf(length,sizeof(length),"Content-Length: %" PRIu64 "\r\n",size);
    if (download)
        snprintf(attachment,sizeof(attachment),"Content-Disposition: attachment; filename=\"%s\"\r\n",download);
    if (location)
        snprintf(loc,sizeof(loc),"Location: /uploads/%s\r\n",location);
    int n = snprintf(header,sizeof(header),
        "%s %s\r\nServer: CorneliaWS/2.0\r\nConnection: close\r\n"
        "Allow: %s\r\nCache-Control: private, no-store\r\n"
        "X-Content-Type-Options: nosniff\r\nContent-Type: application/octet-stream\r\n"
        "%s%s%s\r\n",req->httpv,status,allow(conf),length,attachment,loc);
    return n > 0 && (size_t)n < sizeof(header) &&
        socket_write(req,header,n) == n ? 0 : -1;
}

static const char *file_error(DWORD error) {
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return "404 Not Found";
    if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION ||
        error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) return "409 Conflict";
    if (error == ERROR_DISK_FULL || error == ERROR_HANDLE_DISK_FULL) return "507 Insufficient Storage";
    if (error == ERROR_ACCESS_DENIED || error == ERROR_DELETE_PENDING) return "403 Forbidden";
    return "500 Internal Server Error";
}

static int valid_file(HANDLE file, const char *expected) {
    BY_HANDLE_FILE_INFORMATION info;
    char actual[PATH_CAP];
    return GetFileType(file) == FILE_TYPE_DISK &&
        GetFileInformationByHandle(file,&info) && info.nNumberOfLinks == 1 &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
                                   FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) &&
        !final_dos(file,actual,sizeof(actual)) && !_stricmp(actual,expected);
}

static HANDLE open_file(const char *path, DWORD access, const char **error) {
    HANDLE h = CreateFileA(path,access | FILE_READ_ATTRIBUTES,FILE_SHARE_READ,NULL,
                           OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if (h == INVALID_HANDLE_VALUE) {
        *error = file_error(GetLastError());
        return h;
    }
    if (!valid_file(h,path)) {
        CloseHandle(h); *error = "403 Forbidden"; return INVALID_HANDLE_VALUE;
    }
    return h;
}

static int mark_delete(HANDLE h) {
    FILE_DISPOSITION_INFO info = {TRUE};
    return SetFileInformationByHandle(h,FileDispositionInfo,&info,sizeof(info)) ? 0 : -1;
}

static HANDLE make_temp(const upload_root *root, char *path) {
    for (int attempt = 0; attempt < 8; ++attempt) {
        unsigned char random[16];
        char name[64] = ".corny-upload-";
        size_t used = strlen(name);
        if (BCryptGenRandom(NULL,random,sizeof(random),BCRYPT_USE_SYSTEM_PREFERRED_RNG)) break;
        static const char hex[] = "0123456789abcdef";
        for (size_t i = 0; i < sizeof(random); ++i) {
            name[used++] = hex[random[i] >> 4]; name[used++] = hex[random[i] & 15];
        }
        strcpy(name+used,".tmp");
        if (child_path(path,PATH_CAP,root->path,name)) break;
        HANDLE h = CreateFileA(path,GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES,0,NULL,
            CREATE_NEW,FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,NULL);
        if (h != INVALID_HANDLE_VALUE) {
            if (valid_file(h,path)) return h;
            /* Identity was not validated: do not delete any unexpected file. */
            CloseHandle(h); SetLastError(ERROR_ACCESS_DENIED); return INVALID_HANDLE_VALUE;
        }
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS)
            return INVALID_HANDLE_VALUE;
    }
    SetLastError(ERROR_CANNOT_MAKE);
    return INVALID_HANDLE_VALUE;
}

/* Win32 SetFileInformationByHandle commonly requires RootDirectory=NULL,
 * even for a same-directory rename; unlike the native NT interface, a
 * non-NULL relative root can fail with ERROR_INVALID_PARAMETER.
 * Use the absolute canonical target derived from our pinned directory.
 * The source remains an opened handle, and ReplaceIfExists=FALSE protects
 * concurrent creates. Ancestors above CORNELIA_HOME remain trusted. */
static int publish(HANDLE h, const upload_root *root, const char *name,
                   const char *path) {
    char actual[PATH_CAP], expected[PATH_CAP];
    if (final_dos(root->root,actual,sizeof(actual)) ||
        _stricmp(actual,root->path) ||
        child_path(expected,sizeof(expected),actual,name) ||
        _stricmp(expected,path)) {
        SetLastError(ERROR_ACCESS_DENIED);
        return -1;
    }
    WCHAR wide[MAX_PATH];
    int chars = MultiByteToWideChar(CP_ACP,MB_ERR_INVALID_CHARS,expected,-1,
                                    wide,MAX_PATH);
    if (!chars) return -1;
    size_t bytes = offsetof(FILE_RENAME_INFO,FileName)+(size_t)chars*sizeof(WCHAR);
    if (bytes < sizeof(FILE_RENAME_INFO)) bytes = sizeof(FILE_RENAME_INFO);
    FILE_RENAME_INFO *info = calloc(1,bytes);
    if (!info) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return -1; }
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = NULL;
    info->FileNameLength = (DWORD)((chars-1)*sizeof(WCHAR));
    memcpy(info->FileName,wide,(size_t)chars*sizeof(WCHAR));
    BOOL ok = SetFileInformationByHandle(h,FileRenameInfo,info,(DWORD)bytes);
    DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    free(info);
    SetLastError(error);
    return ok ? 0 : -1;
}

static void upload_error(const char *operation, DWORD error) {
    /* Report the stage and native error code, not the user, password or data. */
    fprintf(stderr,"Windows upload %s failed (Win32 error %lu).\n",
            operation,(unsigned long)error);
    logc(1,"Windows upload %s failed (Win32 error %lu).\n",
         operation,(unsigned long)error);
}

static const char *put_file(http_request *req, const upload_root *root, const char *path) {
    char temp[PATH_CAP];
    HANDLE h = make_temp(root,temp);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        upload_error("CreateFile/validate temporary file",error);
        return file_error(error);
    }
    const char *status = "201 Created";
    size_t offset = 0, len = (size_t)req->post_data_len;
    while (offset < len) {
        DWORD n = 0;
        DWORD wanted = (DWORD)(len-offset);
        if (!WriteFile(h,req->post_data+offset,wanted,&n,NULL)) {
            DWORD error = GetLastError();
            upload_error("WriteFile",error);
            status = file_error(error); goto cleanup;
        }
        if (!n) {
            upload_error("WriteFile zero bytes",ERROR_WRITE_FAULT);
            status = "500 Internal Server Error"; goto cleanup;
        }
        offset += n;
    }
    if (!FlushFileBuffers(h)) {
        DWORD error = GetLastError();
        upload_error("FlushFileBuffers",error);
        status = file_error(error); goto cleanup;
    }
    if (publish(h,root,req->file,path)) {
        DWORD error = GetLastError();
        /* Files, directories and reparse points occupying the requested name
           are not replaced. Another simultaneous PUT may have won the race. */
        status = GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES ?
                 "409 Conflict" : file_error(error);
        if (strcmp(status,"409 Conflict")) upload_error("FileRenameInfo",error);
        goto cleanup;
    }
    if (!CloseHandle(h)) {
        upload_error("CloseHandle after publish",GetLastError());
        return "500 Internal Server Error";
    }
    return status;
cleanup:
    /* Delete only our own open temporary file, not a path possibly replaced
       by another process. A process crash may leave an inaccessible .tmp. */
    if (mark_delete(h)) upload_error("temporary file cleanup",GetLastError());
    CloseHandle(h);
    return status;
}

static void download_file(http_request *req, const server_conf *conf, HANDLE file) {
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file,&size) || size.QuadPart < 0) {
        respond(req,conf,"500 Internal Server Error",0,NULL,NULL); return;
    }
    uint64_t remaining = (uint64_t)size.QuadPart;
    if (respond(req,conf,"200 OK",remaining,req->file,NULL) || !strcmp(req->method,"HEAD"))
        return;
    char buffer[16384];
    while (remaining) {
        DWORD count = 0, wanted = remaining < sizeof(buffer) ? (DWORD)remaining : sizeof(buffer);
        if (!ReadFile(file,buffer,wanted,&count,NULL) || !count ||
            socket_write(req,buffer,(int)count) != (int)count) break;
        remaining -= count;
    }
}

/* Called after strict HTTP framing and normal authentication, before CGI or
 * static dispatch, with a connection closed on every return. */
void corny_win_upload_response(http_request *req, const server_conf *conf,
                               int length_headers, unsigned long body_len) {
    const char *status = NULL, *value;
    int put = !strcmp(req->method,"PUT"), del = !strcmp(req->method,"DELETE");
    int get = !strcmp(req->method,"GET") || !strcmp(req->method,"HEAD");
    int options = !strcmp(req->method,"OPTIONS");
    const auth_conf *realm = upload_realm(conf);
    if (!corny_win_upload_gate(req,conf) || req->authenticated_realm != realm ||
        !req->authenticated_user[0]) { status = "403 Forbidden"; goto reject; }
    if ((!put && !del && !get && !options) || (put && !can_put(conf)) ||
        (del && !can_delete(conf))) { status = "405 Method Not Allowed"; goto reject; }
    if (strchr(req->request,'?')) { status = "400 Bad Request"; goto reject; }
    if (!options && (_stricmp(req->path,UPLOAD_ROUTE) || !name_ok(conf,req->file))) {
        status = "403 Forbidden"; goto reject;
    }
    if (options && _stricmp(req->auth_target,"/uploads") &&
        (_stricmp(req->path,UPLOAD_ROUTE) || (req->file[0] && !name_ok(conf,req->file)))) {
        status = "403 Forbidden"; goto reject;
    }
    if ((put || del) && !write_intent(req)) { status = "403 Forbidden"; goto reject; }
    if (body_len && !put) { status = "400 Bad Request"; goto reject; }
    if (put && length_headers != 1) { status = "411 Length Required"; goto reject; }
    if (put && (body_len > UPLOAD_LIMIT || body_len > conf->max_post_data)) {
        status = "413 Payload Too Large"; goto reject;
    }
    if (put && (header_count(req,"Content-Range",&value) ||
                header_count(req,"Content-Encoding",&value))) {
        status = "400 Bad Request"; goto reject;
    }
    /* Only the create-only semantics are supported; don't silently ignore
       preconditions on PUT/DELETE. If-None-Match: * is accepted on PUT. */
    if ((put || del) && (header_count(req,"If-Match",&value) ||
        header_count(req,"If-Unmodified-Since",&value) ||
        header_count(req,"If-Modified-Since",&value) ||
        header_count(req,"If-Range",&value))) { status = "400 Bad Request"; goto reject; }
    int none = header_count(req,"If-None-Match",&value);
    if ((put || del) && none && (!put || none != 1 || strcmp(value,"*"))) {
        status = "400 Bad Request"; goto reject;
    }
    int expect = header_count(req,"Expect",&value);
    if (expect && (expect != 1 || _stricmp(value,"100-continue") || !put || !body_len ||
                   strcmp(req->httpv,"HTTP/1.1"))) { status = "417 Expectation Failed"; goto reject; }
    upload_root root;
    int opened = open_root(conf,&root);
    if (opened) { status = opened > 0 ? "404 Not Found" : "403 Forbidden"; goto reject; }
    if (options) {
        close_root(&root); respond(req,conf,"204 No Content",0,NULL,NULL); return;
    }
    char path[PATH_CAP];
    if (child_path(path,sizeof(path),root.path,req->file)) {
        close_root(&root); status = "403 Forbidden"; goto reject;
    }
    if (put) {
        /* Check collisions before reading the body. Rename is still the
           authority in case another request races after this check. */
        DWORD attrs = GetFileAttributesA(path);
        DWORD error = GetLastError();
        if (attrs != INVALID_FILE_ATTRIBUTES) {
            close_root(&root);
            status = (attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY |
                               FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ?
                     "403 Forbidden" : none ? "412 Precondition Failed" : "409 Conflict";
            goto reject;
        }
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            close_root(&root); status = file_error(error); goto reject;
        }
        static const char interim[] = "HTTP/1.1 100 Continue\r\n\r\n";
        if (expect && socket_write(req,interim,sizeof(interim)-1) != sizeof(interim)-1) {
            close_root(&root); return;
        }
        if (body_len && read_post_data(req,(unsigned int)body_len) < 0) {
            close_root(&root); return; /* No file created on a truncated body. */
        }
        status = put_file(req,&root,path);
        if (none && !strcmp(status,"409 Conflict")) status = "412 Precondition Failed";
        close_root(&root);
        if (!strcmp(status,"201 Created"))
            logc(0,"UPLOAD|PUT|%s|%s|%d\n",req->authenticated_user,req->file,req->post_data_len);
        respond(req,conf,status,0,NULL,!strcmp(status,"201 Created") ? req->file : NULL);
        return;
    }
    HANDLE file = open_file(path,del ? DELETE : GENERIC_READ,&status);
    if (file == INVALID_HANDLE_VALUE) { close_root(&root); goto reject; }
    if (del) {
        int deleted = mark_delete(file) == 0;
        DWORD error = deleted ? ERROR_SUCCESS : GetLastError();
        if (!deleted) upload_error("FileDispositionInfo",error);
        CloseHandle(file);
        close_root(&root);
        if (deleted) logc(0,"UPLOAD|DELETE|%s|%s\n",req->authenticated_user,req->file);
        respond(req,conf,deleted ? "204 No Content" : file_error(error),0,NULL,NULL);
        return;
    }
    download_file(req,conf,file);
    CloseHandle(file);
    close_root(&root);
    return;
reject:
    respond(req,conf,status,0,NULL,NULL);
}
