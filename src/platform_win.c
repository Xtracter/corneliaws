/* Native Windows transport/process layer for CorneliaWS. */
#include "../include/platform_win.h"
#include "../include/conf.h"
#include <stdint.h>
#include <inttypes.h>
#include <limits.h>
#include <io.h>

#ifndef NO_SSL
#include <openssl/ssl.h>
#include <openssl/err.h>
#endif

extern server_conf serv_conf;
extern int c_debug, dump_req;

#define WIN_MAX_WORKERS 64
#define WIN_POLL_MS 250

typedef struct {
    HANDLE process;
    corny_socket socket;
} win_worker;

static volatile LONG running = 1;

static BOOL WINAPI console_stop(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT ||
        event == CTRL_CLOSE_EVENT || event == CTRL_SHUTDOWN_EVENT) {
        InterlockedExchange(&running, 0);
        return TRUE;
    }
    return FALSE;
}

static int is_running(void) {
    return InterlockedCompareExchange(&running, 1, 1) == 1;
}

static void win_error(const char *action) {
    fprintf(stderr, "%s failed (Windows error %lu)\n", action,
            (unsigned long)GetLastError());
}

static void socket_error(const char *action) {
    fprintf(stderr, "%s failed (Winsock error %d)\n", action, WSAGetLastError());
}

static int socket_result(int result) {
    if (result == SOCKET_ERROR) {
        int error = WSAGetLastError();
        errno = error == WSAEINTR ? EINTR :
                error == WSAETIMEDOUT || error == WSAEWOULDBLOCK ? EAGAIN : EIO;
        return -1;
    }
    return result;
}

int corny_win_recv(corny_socket s, char *buffer, int len) {
    return socket_result(recv(s, buffer, len, 0));
}

int corny_win_send(corny_socket s, const char *buffer, int len) {
    return socket_result(send(s, buffer, len, 0));
}

/* On Windows SO_RCVTIMEO and SO_SNDTIMEO use milliseconds, not timeval. */
int corny_win_timeout(corny_socket s, long microseconds) {
    DWORD ms = microseconds > 0
        ? (DWORD)(((unsigned long)microseconds + 999UL) / 1000UL) : 500;
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms))
            == SOCKET_ERROR) return -1;
    /* Bound writes too, but do not use a very short keep-alive read timeout. */
    if (ms < 10000) ms = 10000;
    return setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&ms, sizeof(ms))
            == SOCKET_ERROR ? -1 : 0;
}

static corny_socket open_listener(unsigned int port, const char *bind_address) {
    corny_socket listener = WSASocketA(AF_INET, SOCK_STREAM, IPPROTO_TCP,
                                       NULL, 0, WSA_FLAG_NO_HANDLE_INHERIT);
    if (listener == INVALID_SOCKET) {
        socket_error("WSASocket"); return INVALID_SOCKET;
    }
    BOOL exclusive = TRUE;
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u_short)port);
    if (inet_pton(AF_INET, bind_address, &addr.sin_addr) != 1) {
        fprintf(stderr, "Invalid Windows bind address: %s\n", bind_address);
        closesocket(listener);
        return INVALID_SOCKET;
    }
    if (setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   (const char *)&exclusive, sizeof(exclusive)) == SOCKET_ERROR ||
        bind(listener, (struct sockaddr *)&addr, sizeof(addr)) == SOCKET_ERROR ||
        listen(listener, SOMAXCONN) == SOCKET_ERROR) {
        socket_error("bind/listen");
        closesocket(listener);
        return INVALID_SOCKET;
    }
    u_long nonblocking = 1;
    if (ioctlsocket(listener, FIONBIO, &nonblocking) == SOCKET_ERROR) {
        socket_error("Listener nonblocking mode");
        closesocket(listener);
        return INVALID_SOCKET;
    }
    return listener;
}

static int read_info(HANDLE pipe, WSAPROTOCOL_INFOA *info) {
    DWORD total = 0;
    while (total < sizeof(*info)) {
        DWORD count = 0;
        if (!ReadFile(pipe, (char *)info + total,
                      (DWORD)sizeof(*info) - total, &count, NULL) || !count)
            return -1;
        total += count;
    }
    return 0;
}

/* The child receives only a private pipe, not the listening socket or other
 * process handles. WSADuplicateSocket creates provider-compatible information
 * for that specific child PID. The child's WSASocket imports it. */
static HANDLE spawn_worker(corny_socket client, HANDLE job) {
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE read_end = NULL, write_end = NULL;
    PROCESS_INFORMATION process = {0};
    STARTUPINFOEXA startup = {0};
    SIZE_T attr_size = 0;
    int attr_initialized = 0, success = 0;
    char exe[32768];
    char *command = NULL;
    startup.StartupInfo.cb = sizeof(startup);

    if (!CreatePipe(&read_end, &write_end, &sa, 0) ||
        !SetHandleInformation(write_end, HANDLE_FLAG_INHERIT, 0)) goto done;

    InitializeProcThreadAttributeList(NULL, 1, 0, &attr_size);
    startup.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)malloc(attr_size);
    if (!startup.lpAttributeList ||
        !InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &attr_size))
        goto done;
    attr_initialized = 1;
    if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0,
            PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &read_end, sizeof(read_end), NULL, NULL))
        goto done;

    DWORD exe_len = GetModuleFileNameA(NULL, exe, sizeof(exe));
    if (!exe_len || exe_len >= sizeof(exe)) goto done;
    const char *original = GetCommandLineA();
    size_t original_len = strlen(original);
    if (original_len > 32000) goto done;
    command = malloc(original_len + 100);
    if (!command) goto done;
    snprintf(command, original_len + 100, "%s --worker-pipe %" PRIuPTR,
             original, (uintptr_t)read_end);

    if (!CreateProcessA(exe, command, NULL, NULL, TRUE,
            EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP,
            NULL, NULL, &startup.StartupInfo, &process)) goto done;
    CloseHandle(read_end);
    read_end = NULL;
    if (!AssignProcessToJobObject(job, process.hProcess)) goto done;

    WSAPROTOCOL_INFOA info;
    if (WSADuplicateSocketA(client, process.dwProcessId, &info) == SOCKET_ERROR) {
        socket_error("WSADuplicateSocket"); goto done;
    }
    DWORD written = 0;
    if (!WriteFile(write_end, &info, sizeof(info), &written, NULL) ||
        written != sizeof(info)) goto done;
    CloseHandle(write_end);
    write_end = NULL;
    if (ResumeThread(process.hThread) == (DWORD)-1) goto done;
    success = 1;

done:
    if (!success) {
        win_error("Worker launch");
        if (process.hProcess) {
            TerminateProcess(process.hProcess, 1);
            CloseHandle(process.hProcess);
            process.hProcess = NULL;
        }
    }
    if (process.hThread) CloseHandle(process.hThread);
    if (read_end) CloseHandle(read_end);
    if (write_end) CloseHandle(write_end);
    if (attr_initialized) DeleteProcThreadAttributeList(startup.lpAttributeList);
    free(startup.lpAttributeList);
    free(command);
    return process.hProcess;
}

#ifndef NO_SSL
static SSL_CTX *tls_context(const server_conf *conf) {
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx || !SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) ||
        SSL_CTX_use_certificate_chain_file(ctx, conf->certcrt) != 1 ||
        SSL_CTX_use_PrivateKey_file(ctx, conf->keycrt, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(ctx) != 1) {
        fprintf(stderr, "Unable to initialize TLS certificate/key.\n");
        ERR_print_errors_fp(stderr);
        SSL_CTX_free(ctx);
        return NULL;
    }
    SSL_CTX_set_options(ctx, SSL_OP_NO_COMPRESSION);
    return ctx;
}
#endif

/*
 * A rejected request may have bytes already queued at the TCP layer.
 * SD_BOTH can reset that socket and lose an otherwise complete response.
 *
 * Finish the send side (after TLS close_notify, when TLS was established)
 * and discard only bounded raw transport bytes. Never parse these bytes as
 * requests or deliver them to a handler. The short deadline, byte cap and
 * nonblocking recv prevent a client from keeping a worker alive indefinitely.
 * Exceptionally large/slow rejected bodies can still be cut off.
 */
#define WIN_CLOSE_DRAIN_MS 250ULL
#define WIN_CLOSE_DRAIN_BYTES (64U * 1024U)

static void finish_connection(corny_socket client) {
    if (shutdown(client, SD_SEND) == SOCKET_ERROR) return;
    u_long nonblocking = 1;
    if (ioctlsocket(client, FIONBIO, &nonblocking) == SOCKET_ERROR) return;

    const ULONGLONG deadline = GetTickCount64() + WIN_CLOSE_DRAIN_MS;
    size_t remaining = WIN_CLOSE_DRAIN_BYTES;
    char discard[4096];
    while (remaining) {
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) break;
        unsigned long ms = (unsigned long)(deadline - now);
        struct timeval tv;
        tv.tv_sec = (long)(ms / 1000UL);
        tv.tv_usec = (long)((ms % 1000UL) * 1000UL);
        fd_set reads;
        FD_ZERO(&reads);
        FD_SET(client, &reads);
        int ready = select(0, &reads, NULL, NULL, &tv);
        if (ready <= 0) break;
        int wanted = (int)(remaining < sizeof(discard) ? remaining : sizeof(discard));
        int n = recv(client, discard, wanted, 0);
        if (!n) break; /* peer FIN */
        if (n == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAEWOULDBLOCK) continue;
            break;
        }
        remaining -= (size_t)n;
    }
    SecureZeroMemory(discard, sizeof(discard));
}

static int serve_worker(HANDLE pipe, int tls) {
    WSAPROTOCOL_INFOA info;
    int result = read_info(pipe, &info);
    CloseHandle(pipe);
    if (result < 0) return 1;
    corny_socket client = WSASocketA(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO,
                                    FROM_PROTOCOL_INFO, &info, 0,
                                    WSA_FLAG_NO_HANDLE_INHERIT);
    if (client == INVALID_SOCKET) { socket_error("Worker WSASocket"); return 1; }
    struct sockaddr_in peer;
    int peer_len = sizeof(peer);
    char ip[INET_ADDRSTRLEN] = {0};
    result = 1;
    /* The parent listener controls which local interfaces accept connections.
     * Workers receive its accepted socket; keep the real peer IP for auth/CGI. */
    if (getpeername(client, (struct sockaddr *)&peer, &peer_len) == SOCKET_ERROR ||
        peer.sin_family != AF_INET ||
        !inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip))) goto done;

    if (!tls) {
        handle_request(client, ip, NULL);
        result = 0;
    }
#ifndef NO_SSL
    else {
        /* OpenSSL's SSL_set_fd API uses int, even on Win64. Reject rather
           than truncate a SOCKET value that cannot be represented. */
        if (client > INT_MAX || corny_win_timeout(client, 10000000) < 0) goto done;
        SSL_CTX *ctx = tls_context(&serv_conf);
        SSL *ssl = ctx ? SSL_new(ctx) : NULL;
        if (ssl && SSL_set_fd(ssl, (int)client) == 1 && SSL_accept(ssl) == 1) {
            SSL_set_mode(ssl, SSL_MODE_AUTO_RETRY);
            handle_request(client, ip, ssl);
            SSL_shutdown(ssl);
            result = 0;
        } else {
            ERR_print_errors_fp(stderr);
        }
        SSL_free(ssl);
        SSL_CTX_free(ctx);
    }
#endif
done:
    /* Successful worker here means the protocol handler ran, not that every
       request returned 2xx. Preserve 4xx/5xx responses as well. Bad peers or
       failed TLS handshakes need no response-drain window. */
    if (result == 0) finish_connection(client);
    else shutdown(client, SD_BOTH);
    closesocket(client);
    return result;
}

static int serve_parent(unsigned int port, int tls) {
#ifndef NO_SSL
    if (tls) {
        SSL_CTX *ctx = tls_context(&serv_conf);
        if (!ctx) return 1; /* Fail before binding if the certificate is invalid. */
        SSL_CTX_free(ctx);
    }
#endif
    corny_socket listener = open_listener(port, serv_conf.bind_address);
    if (listener == INVALID_SOCKET) return 1;
    HANDLE job = CreateJobObjectA(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                          &limits, sizeof(limits)) ||
        !SetConsoleCtrlHandler(console_stop, TRUE)) {
        win_error("Shutdown/job setup");
        if (job) CloseHandle(job);
        closesocket(listener);
        return 1;
    }
    win_worker workers[WIN_MAX_WORKERS] = {0};
    printf("Cornelia listening on %s:%u [%s]\n", serv_conf.bind_address,
           port, tls ? "HTTPS/TLS" : "HTTP");
    printf("Server PID: %lu (Ctrl+C to stop)\n", (unsigned long)GetCurrentProcessId());
    fflush(stdout);
    int status = 0;
    while (is_running()) {
        int free_slot = -1;
        for (int i = 0; i < WIN_MAX_WORKERS; ++i) {
            if (workers[i].process &&
                WaitForSingleObject(workers[i].process, 0) == WAIT_OBJECT_0) {
                CloseHandle(workers[i].process);
                closesocket(workers[i].socket);
                workers[i].process = NULL;
            }
            if (!workers[i].process) free_slot = i;
        }
        /* Backpressure: keep the connection queue in the kernel when full. */
        if (free_slot < 0) { Sleep(WIN_POLL_MS); continue; }
        fd_set reads;
        FD_ZERO(&reads);
        FD_SET(listener, &reads);
        struct timeval tv = {0, WIN_POLL_MS * 1000};
        int ready = select(0, &reads, NULL, NULL, &tv);
        if (!is_running()) break;
        if (ready == SOCKET_ERROR) { socket_error("select"); status = 1; break; }
        if (!ready) continue;
        corny_socket client = accept(listener, NULL, NULL);
        if (client == INVALID_SOCKET) {
            if (WSAGetLastError() != WSAEWOULDBLOCK) socket_error("accept");
            continue;
        }
        if (!is_running()) { closesocket(client); break; }
        /* Winsock accept inherits listener properties. The worker uses
           blocking read/write with finite socket timeouts. */
        u_long blocking = 0;
        if (ioctlsocket(client, FIONBIO, &blocking) == SOCKET_ERROR) {
            socket_error("Client blocking mode");
            closesocket(client);
            continue;
        }
        SetHandleInformation((HANDLE)client, HANDLE_FLAG_INHERIT, 0);
        HANDLE child = spawn_worker(client, job);
        if (!child) { closesocket(client); continue; }
        workers[free_slot].process = child;
        /* Retain the original SOCKET until the worker has finished. */
        workers[free_slot].socket = client;
    }
    closesocket(listener);
    /* Close the job to terminate outstanding workers, then release handles. */
    CloseHandle(job);
    for (int i = 0; i < WIN_MAX_WORKERS; ++i) {
        if (workers[i].process) {
            WaitForSingleObject(workers[i].process, 2000);
            CloseHandle(workers[i].process);
            closesocket(workers[i].socket);
        }
    }
    SetConsoleCtrlHandler(console_stop, FALSE);
    printf("Cornelia Windows listener exiting.\n");
    return status;
}

static void usage_win(void) {
    printf("\nCornelia Web Server - Windows\n");
    printf("Copyright (c) CrazedoutSoft / Fredrik Roos\n\n");

#ifdef NO_SSL
    printf("Usage: cornelia_d.exe [OPTIONS]\n\n");
#else
    printf("Usage: cornelia_tls.exe [OPTIONS]\n\n");
#endif

    printf("Options:\n");
    printf("  -http          Start HTTP server (default)\n");

#ifndef NO_SSL
    printf("  -tls           Start HTTPS/TLS server\n");
    printf("  -tls_p PORT    Specify HTTPS port\n");
    printf("  -tsl_p PORT    Alias for -tls_p\n");
#endif

    printf("  -p PORT        Specify HTTP port\n");
    printf("  -c CONFIG      Specify configuration file\n");
    printf("  -i             Display server configuration and exit\n");
    printf("  -d             Enable debug mode\n");
    printf("  -head          Display HTTP request headers\n");
    printf("  -h, --help     Display this help message\n");

    printf("\nDefaults:\n");
    printf("  HTTP port:     8080\n");
    printf("  HTTPS port:    8443 (TLS build)\n");
    printf("  Configuration: conf/corny-windows.conf\n");
    printf("  Bind address:  127.0.0.1\n");
    printf("\nEnvironment:\n");
    printf("  CORNELIA_HOME  Cornelia installation directory\n");
    printf("\nPress Ctrl+C to stop the server.\n\n");
}

/*
static void usage_win(void) {
    printf("CorneliaWS Windows (local static and CGI development)\n"
           "cornelia_d.exe [-http|-tls] [-p PORT] [-tsl_p PORT]\n"
           "               [-c CONFIG] [-i] [-d] [--help]\n"
           "Default config: conf/corny-windows.conf; Ctrl+C stops the server.\n");
}
*/
static int parse_port(const char *value, unsigned int *port) {
    char *end;
    unsigned long n = strtoul(value, &end, 10);
    if (!*value || *end || n == 0 || n > 65535) return -1;
    *port = (unsigned int)n;
    return 0;
}

int corny_windows_main(int argc, char **argv) {
    const char *config = "conf/corny-windows.conf";
    unsigned int http_port = 0, tls_port = 0;
    int tls = 0, print = 0;
    HANDLE worker_pipe = NULL;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage_win(); return 0;
        } else if (!strcmp(argv[i], "-http")) tls = 0;
        else if (!strcmp(argv[i], "-tls")) tls = 1;
        else if (!strcmp(argv[i], "-i")) print = 1;
        else if (!strcmp(argv[i], "-d")) c_debug = 1;
        else if (!strcmp(argv[i], "-head")) dump_req = 1;
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) config = argv[++i];
        else if (!strcmp(argv[i], "-p") && i + 1 < argc) {
            if (parse_port(argv[++i], &http_port)) goto invalid;
        } else if ((!strcmp(argv[i], "-tsl_p") || !strcmp(argv[i], "-tls_p")) && i + 1 < argc) {
            if (parse_port(argv[++i], &tls_port)) goto invalid;
        } else if (!strcmp(argv[i], "--worker-pipe") && i + 1 == argc - 1) {
            char *end;
            uintmax_t value = strtoumax(argv[++i], &end, 10);
            if (*end || !value || value > UINTPTR_MAX || worker_pipe) goto invalid;
            worker_pipe = (HANDLE)(uintptr_t)value;
        } else goto invalid;
    }
#ifdef NO_SSL
    if (tls) {
        fprintf(stderr, "This binary has no TLS. Build 'make -f makefile.windows tls'.\n");
        return 1;
    }
#endif
    char home[MAX_PATH];
    const char *configured_home = getenv("CORNELIA_HOME");
    DWORD length = configured_home && *configured_home
        ? GetFullPathNameA(configured_home, sizeof(home), home, NULL)
        : GetCurrentDirectoryA(sizeof(home), home);
    if (!length || length >= sizeof(home) || !SetCurrentDirectoryA(home) ||
        _putenv_s("CORNELIA_HOME", home)) {
        fprintf(stderr, "Invalid CORNELIA_HOME (use an existing local directory).\n");
        return 1;
    }

    /* The preview is also distributed as an overlay without historic logs. */
    if (!worker_pipe && !CreateDirectoryA("log", NULL) &&
        GetLastError() != ERROR_ALREADY_EXISTS)
        fprintf(stderr, "Unable to create local log directory.\n");

    memset(&serv_conf, 0, sizeof(serv_conf));
    if (init_conf(config, &serv_conf) != 0) {
        free_conf(&serv_conf); return 1;
    }
    if (!serv_conf.www_root[0]) strcpy(serv_conf.www_root, "www");
    if (!serv_conf.default_page[0]) strcpy(serv_conf.default_page, "index.html");
    if (!serv_conf.server_name[0]) strcpy(serv_conf.server_name, "CorneliaWS");
    if (!serv_conf.max_keep_alive_requests) serv_conf.max_keep_alive_requests = 100;
    if (!serv_conf.keep_alive_timeout) serv_conf.keep_alive_timeout = 2000000;
    if (http_port) serv_conf.port = http_port;
    if (tls_port) serv_conf.tls_port = tls_port;
    if (!serv_conf.port) serv_conf.port = 8080;
    if (!serv_conf.tls_port) serv_conf.tls_port = 8443;
    if (serv_conf.port > 65535 || serv_conf.tls_port > 65535) {
        fprintf(stderr, "Configuration has an invalid port.\n");
        free_conf(&serv_conf); return 1;
    }
    if (print) {
        print_server_conf(&serv_conf); free_conf(&serv_conf); return 0;
    }
    if (serv_conf.v_proxys[0] ||
                         serv_conf.v_hosts[0] || serv_conf.v_files[0] ||
                         serv_conf.uep[0] ||
                         !strcmp(serv_conf.allow_dir_listing, "yes")) {
        fprintf(stderr, "Windows preview supports static files, CGI and an isolated upload store; proxy, virtual routes,\n"
                        "and directory listing are not supported.\n"
                        "Use conf/corny-windows.conf.\n");
        free_conf(&serv_conf); return 1;
    }
    if (corny_win_cgi_config(&serv_conf) || corny_win_upload_config(&serv_conf)) {
        free_conf(&serv_conf); return 1;
    }
    WSADATA data;
    int error = WSAStartup(MAKEWORD(2, 2), &data);
    if (error) {
        fprintf(stderr, "WSAStartup failed: %d\n", error);
        free_conf(&serv_conf); return 1;
    }
    int result = worker_pipe ? serve_worker(worker_pipe, tls)
                            : serve_parent(tls ? serv_conf.tls_port : serv_conf.port, tls);
    WSACleanup();
    free_conf(&serv_conf);
    return result;

invalid:
    fprintf(stderr, "Invalid or unsupported Windows command-line option.\n");
    usage_win();
    return 1;
}
