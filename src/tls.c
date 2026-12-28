/*
Copyright (c) 2022 CrazedoutSoft / Fredrik Roos

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
*/

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "../include/tls.h"
#include "../include/webs.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <poll.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <arpa/inet.h>
#include <openssl/ssl.h>
#include <openssl/err.h>

static volatile sig_atomic_t tls_running = 1;

static void tls_shutdown_hook(int sig)
{
    (void)sig;
    tls_running = 0;
}

static void tls_child_handler(int sig)
{
    (void)sig;
    int saved_errno = errno;
    while (waitpid(-1, NULL, WNOHANG) > 0) {
        /* Reap terminated workers. */
    }
    errno = saved_errno;
}

static void init_tls_shutdown_hook(void)
{
    struct sigaction sa = {0};
    sigemptyset(&sa.sa_mask);
    sa.sa_handler = tls_shutdown_hook;
    if (sigaction(SIGTERM, &sa, NULL) < 0 ||
        sigaction(SIGINT, &sa, NULL) < 0) {
        perror("TLS sigaction");
        exit(EXIT_FAILURE);
    }
    sa.sa_handler = tls_child_handler;
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    if (sigaction(SIGCHLD, &sa, NULL) < 0) {
        perror("TLS SIGCHLD");
        exit(EXIT_FAILURE);
    }
    sa.sa_handler = SIG_IGN;
    sa.sa_flags = 0;
    if (sigaction(SIGPIPE, &sa, NULL) < 0) {
        perror("TLS SIGPIPE");
        exit(EXIT_FAILURE);
    }
}

int create_tls_socket(int port, const char *bind_address)
{
    struct sockaddr_in addr = {0};
    int reuse = 1;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        perror("Unable to create TLS socket");
        exit(EXIT_FAILURE);
    }
    if (setsockopt(s, SOL_SOCKET, SO_REUSEADDR,
                   &reuse, sizeof(reuse)) < 0) {
        perror("TLS SO_REUSEADDR");
        close(s);
        exit(EXIT_FAILURE);
    }
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, bind_address, &addr.sin_addr) != 1) {
        fprintf(stderr, "Invalid TLS bind address: %s\n", bind_address);
        close(s);
        exit(EXIT_FAILURE);
    }
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("Unable to bind TLS socket");
        close(s);
        exit(EXIT_FAILURE);
    }
    if (listen(s, SOMAXCONN) < 0) {
        perror("Unable to listen");
        close(s);
        exit(EXIT_FAILURE);
    }
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0 || fcntl(s, F_SETFL, flags | O_NONBLOCK) < 0) {
        perror("TLS fcntl");
        close(s);
        exit(EXIT_FAILURE);
    }
    return s;
}

SSL_CTX *create_context(void)
{
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx) {
        ERR_print_errors_fp(stderr);
        exit(EXIT_FAILURE);
    }
    if (!SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION)) {
        ERR_print_errors_fp(stderr);
        SSL_CTX_free(ctx);
        exit(EXIT_FAILURE);
    }
    SSL_CTX_set_options(ctx, SSL_OP_NO_COMPRESSION);
    return ctx;
}

void configure_context(SSL_CTX *ctx, const char *cert, const char *key)
{
    if (SSL_CTX_use_certificate_chain_file(ctx, cert) <= 0 ||
        SSL_CTX_use_PrivateKey_file(ctx, key, SSL_FILETYPE_PEM) <= 0 ||
        SSL_CTX_check_private_key(ctx) != 1) {
        fprintf(stderr, "Unable to configure TLS certificate/private key\n");
        ERR_print_errors_fp(stderr);
        exit(EXIT_FAILURE);
    }
}

static void handle_tls_client(int client, SSL_CTX *ctx,
                              const server_conf *conf,
                              const struct sockaddr_in *cli)
{
    char cip[INET_ADDRSTRLEN] = {0};
    struct timeval tv = { .tv_sec = 10, .tv_usec = 0 };
    inet_ntop(AF_INET, &cli->sin_addr, cip, sizeof(cip));
    if (setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0 ||
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) < 0) {
        perror("TLS client timeout");
        return;
    }
    /* The worker uses blocking SSL_read/SSL_write with socket timeouts. */
    int flags = fcntl(client, F_GETFL, 0);
    if (flags < 0 || fcntl(client, F_SETFL, flags & ~O_NONBLOCK) < 0) {
        perror("TLS client blocking mode");
        return;
    }
    SSL *ssl = SSL_new(ctx);
    if (!ssl) {
        ERR_print_errors_fp(stderr);
        return;
    }
    if (SSL_set_fd(ssl, client) != 1) {
        ERR_print_errors_fp(stderr);
        SSL_free(ssl);
        return;
    }
    SSL_set_mode(ssl, SSL_MODE_AUTO_RETRY);
    int result = SSL_accept(ssl);
    if (result != 1) {
        int error = SSL_get_error(ssl, result);
        fprintf(stderr, "TLS handshake failed [%s], error=%d\n", cip, error);
        ERR_print_errors_fp(stderr);
        SSL_free(ssl);
        return;
    }
    (void)conf; /* HTTP and TLS use the same receive timeout in handle_request. */
    handle_request(client, cip, ssl);
    SSL_shutdown(ssl);
    SSL_free(ssl);
}

void init_tls_server(const server_conf *serv_conf)
{
    tls_running = 1;
    init_tls_shutdown_hook();
    SSL_CTX *ctx = create_context();
    configure_context(ctx, serv_conf->certcrt, serv_conf->keycrt);
    int sock = create_tls_socket(serv_conf->tls_port, serv_conf->bind_address);
    printf("\nCornelia listening on %s:%d [HTTPS/TLS]\n",
           serv_conf->bind_address, serv_conf->tls_port);
    printf("TLS Server PID: %ld\n", (long)getpid());
    fflush(stdout);
    struct pollfd pfd = { .fd = sock, .events = POLLIN };
    while (tls_running) {
        if (check_shutdown(1)) break;
        int ready = poll(&pfd, 1, 1000);
        if (!tls_running) break;
        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("TLS poll");
            break;
        }
        if (ready == 0) continue;
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            fprintf(stderr, "TLS listening socket error\n");
            break;
        }
        if (!(pfd.revents & POLLIN)) continue;
        struct sockaddr_in cli;
        socklen_t len = sizeof(cli);
        int client = accept(sock, (struct sockaddr *)&cli, &len);
        if (client < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            perror("TLS accept");
            continue;
        }
        if (!tls_running) {
            close(client);
            break;
        }
        fflush(NULL);
        pid_t pid = fork();
        if (pid < 0) {
            perror("TLS fork");
            close(client);
            continue;
        }
        if (pid == 0) {
            close(sock);
            signal(SIGTERM, SIG_DFL);
            signal(SIGINT, SIG_DFL);
            signal(SIGCHLD, SIG_DFL);
            handle_tls_client(client, ctx, serv_conf, &cli);
            shutdown(client, SHUT_RDWR);
            close(client);
            SSL_CTX_free(ctx);
            fflush(NULL);
            _exit(EXIT_SUCCESS);
        }
        close(client);
    }
    close(sock);
    SSL_CTX_free(ctx);
    tls_running = 0;
    printf("Cornelia HTTPS/TLS listener exiting.\n");
    fflush(stdout);
}
