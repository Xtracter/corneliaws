/*
Copyright (c) 2022 CrazedoutSoft / Fredrik Roos
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is furnished
to do so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
*/

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <stdlib.h>
#include <netinet/in.h>
#include <ifaddrs.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>

int open_socket_by_ip(const char *ip, int port);

/* Enumerate non-loopback local IPv4 addresses and confirm the local probe. */
int list_ip(int port) {
    struct ifaddrs *interfaces = NULL;
    int found = 0;
    if (getifaddrs(&interfaces) < 0) {
        perror("getifaddrs");
        return -1;
    }

    for (struct ifaddrs *ifa = interfaces; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET)
            continue;
        const struct sockaddr_in *address =
            (const struct sockaddr_in *)ifa->ifa_addr;
        char ip[INET_ADDRSTRLEN];
        if (!inet_ntop(AF_INET, &address->sin_addr, ip, sizeof(ip)) ||
            strcmp(ip, "127.0.0.1") == 0)
            continue;
        int client = open_socket_by_ip(ip, port);
        if (client >= 0) {
            printf("%s is local\n", ip);
            ++found;
            close(client);
        }
    }
    freeifaddrs(interfaces);
    return found;
}

static int open_listener(int port) {
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        perror("Unable to create socket");
        return -1;
    }
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("Unable to bind");
        close(s);
        return -1;
    }
    if (listen(s, SOMAXCONN) < 0) {
        perror("Unable to listen");
        close(s);
        return -1;
    }
    return s;
}

static int accept_peer(int s) {
    struct sockaddr_in cli = {0};
    socklen_t len = sizeof(cli);
    int client;

    printf("accepting\n");
    do {
        client = accept(s, (struct sockaddr *)&cli, &len);
    } while (client < 0 && errno == EINTR);

    if (client < 0) {
        perror("Unable to accept");
        return -1;
    }

    char cip[INET_ADDRSTRLEN];
    int result = 0;
    if (inet_ntop(AF_INET, &cli.sin_addr, cip, sizeof(cip))) {
        printf("%s\n", cip);
    } else {
        perror("inet_ntop");
        result = -1;
    }
    close(client);
    return result;
}

/* Retain the original standalone listener helper and its return contract. */
int create_socket(int port) {
    int s = open_listener(port);
    if (s >= 0 && accept_peer(s) < 0) {
        close(s);
        return -1;
    }
    return s;
}

int open_socket_by_ip(const char *ip, int port) {
    struct sockaddr_in servaddr = {0};
    servaddr.sin_family = AF_INET;
    servaddr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &servaddr.sin_addr) != 1)
        return -1;

    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0)
        return -1;
    int flags = fcntl(sockfd, F_GETFL);
    if (flags < 0 || fcntl(sockfd, F_SETFL, flags | O_NONBLOCK) < 0)
        goto failed;

    if (connect(sockfd, (struct sockaddr *)&servaddr, sizeof(servaddr)) == 0)
        return sockfd;

    /* A nonblocking connect normally reports EINPROGRESS, not success.
       Wait briefly for completion and check the socket error explicitly. */
    if (errno == EINPROGRESS) {
        struct pollfd pfd = {sockfd, POLLOUT, 0};
        int ready;
        do {
            ready = poll(&pfd, 1, 1000);
        } while (ready < 0 && errno == EINTR);

        int error = 0;
        socklen_t len = sizeof(error);
        if (ready > 0 &&
            getsockopt(sockfd, SOL_SOCKET, SO_ERROR, &error, &len) == 0 &&
            error == 0)
            return sockfd;
    }

failed:
    close(sockfd);
    return -1;
}

int get_remote_ip(void) {
    /* Not implemented by this utility. Do not return an undefined value. */
    return -1;
}

int main(void) {
    /* Listen before forking, so the parent cannot probe too early. */
    const int port = 8821;
    int listener = open_listener(port);
    if (listener < 0)
        return EXIT_FAILURE;

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        close(listener);
        return EXIT_FAILURE;
    }
    if (pid == 0) {
        int result = accept_peer(listener);
        close(listener);
        return result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    int found = list_ip(port);
    close(listener);

    /* With no successful probes, the child may still be blocked in accept. */
    if (found <= 0)
        (void)kill(pid, SIGTERM);

    int status;
    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);

    if (found < 0 || waited < 0 ||
        (found > 0 && (!WIFEXITED(status) || WEXITSTATUS(status) != 0)))
        return EXIT_FAILURE;
    return EXIT_SUCCESS;
}
