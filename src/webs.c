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

/*
	This project was initially started to teach my son Alfred C programming.
	Cornelia is his younger sister. She is Small, Fast and Furious...
	/Fredrik.
*/
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "../include/webs.h"
#include "../include/password.h"
#include "../include/http_auth.h"
#include "../include/tls.h"
#include "../include/ssl.h"
#include "../include/conf.h"
#include "../include/misc.h"
#include "../include/base64.h"
#include <strings.h>
#include <limits.h>
#ifndef _WIN32
#include <fcntl.h>
#include <zlib.h>
#else
#include "../include/platform_win.h"
#endif
#ifndef NO_SSL
#include <openssl/ssl.h>
#include <openssl/err.h>
#endif

#define SA struct sockaddr
#define AUTH_REQUEST_SENT		0
#define AUTH_OK				1
#define BAD_AUTH			-1
#define CGI_BIN	 			"/cgi-bin/"

#define CONN_KEEP_ALIVE			1
#define CONN_CLOSE			0
#define MAX_ALLOC			65536
#define MAX_FILE_PATH			4096

#define HTTP_POST			"POST"
#define HTTP_GET			"GET"
#define HTTP_PUT			"PUT"
#define HTTP_DELETE			"DELETE"
#define HTTP_HEAD			"HEAD"
#define HTTP_OPTIONS			"OPTIONS"
#define AUTHORIZATION 			"Authorization="

#define D_204_NO_CONTENT		"204 No Content"
#define D_404_NOT_FOUND			"404 Not Found"
#define D_200_OK			"200 OK"
#define D_500_INTERNAL_SERVER_ERROR 	"500 Internal Server Error"
#define D_403_FORBIDDEN 		"403 Forbidden"
#define BUFF_SIZE 			5000

#define HTTP_PROTO			"http"
#define SSL_PROTO			"ssl"
#define TLS_PROTO			"tls"


int c_debug = 0;
int dump_req=0;
int conf_time=0;
int auto_reload_conf=0;
char local_proto[6];
server_conf serv_conf;
auth_conf   a_conf;

char log_tmp[3072];
char* bad_request;
char* internal_server_error;
char* unauthorized;
char* forbidden;
char* ACAOrigin;
char  conf_file[1024] = "conf/corny.conf";
char  cip[16];
void dump_request(http_request* r);
proxy_target* user_proxy_target = NULL;
void add_user_endpoint(user_endpoint*, server_conf* serv);
void confc(int init);


#define CHUNK_SIZE 4096
#define ACCESS_LOG "log/access.log"
#define ERROR_LOG  "log/error.log"
#define LOG_ERROR   1
#define ACCESS	    0

#ifndef _WIN32
static volatile sig_atomic_t server_running = 1;

static void shutdown_hook(int sig) {
    (void)sig;
    server_running = 0;
}

static void child_handler(int sig) {
    (void)sig;

    int saved_errno = errno;

    while (waitpid(-1, NULL, WNOHANG) > 0) {
        /* Reap terminated child processes. */
    }

    errno = saved_errno;
}

static void init_shutdown_hook(void) {

    struct sigaction sa = {0};

    sigemptyset(&sa.sa_mask);
    sa.sa_handler = shutdown_hook;
    sa.sa_flags = 0;

    if (sigaction(SIGTERM, &sa, NULL) == -1 ||
        sigaction(SIGINT, &sa, NULL) == -1) {
        perror("sigaction");
        exit(EXIT_FAILURE);
    }

    sa.sa_handler = child_handler;
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;

    if (sigaction(SIGCHLD, &sa, NULL) == -1) {
        perror("sigaction SIGCHLD");
        exit(EXIT_FAILURE);
    }

    signal(SIGPIPE, SIG_IGN);
}

void init_server(void) {

    int sockfd;
    int connfd;
    int port = serv_conf.port;
    int reuse = 1;

    struct sockaddr_in servaddr, cli;
    socklen_t len;

    server_running = 1;

    init_shutdown_hook();

    sockfd = socket(AF_INET, SOCK_STREAM, 0);

    if (sockfd == -1) {
        perror("Fatal: Socket creation failed");
        exit(EXIT_FAILURE);
    }

    if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR,
                   &reuse, sizeof(reuse)) < 0) {
        perror("setsockopt(SO_REUSEADDR)");
    }

    memset(&servaddr, 0, sizeof(servaddr));

    servaddr.sin_family = AF_INET;
    if (inet_pton(AF_INET, serv_conf.bind_address, &servaddr.sin_addr) != 1) {
        fprintf(stderr, "Invalid HTTP bind address: %s\n", serv_conf.bind_address);
        close(sockfd);
        exit(EXIT_FAILURE);
    }
    servaddr.sin_port = htons(port);

    if (bind(sockfd, (SA*)&servaddr,
             sizeof(servaddr)) < 0) {

        perror("Fatal: Socket bind failed");
        close(sockfd);
        exit(EXIT_FAILURE);
    }

    if (listen(sockfd, SOMAXCONN) < 0) {
        perror("Fatal: Socket listen failed");
        close(sockfd);
        exit(EXIT_FAILURE);
    }

    printf("\nCornelia listening on %s:%d [HTTP]\n", serv_conf.bind_address, port);
    printf("Server PID: %ld\n", (long)getpid());

    confc(1);

    struct pollfd pfd = {
        .fd = sockfd,
        .events = POLLIN
    };

    while (server_running) {

        if (check_shutdown(1)) {
            break;
        }

        /*
         * Wait for an incoming connection.
         * Wake up every second to check shutdown.
         */
        int ready = poll(&pfd, 1, 1000);

        if (!server_running) {
            break;
        }

        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }

            perror("poll");
            break;
        }

        if (ready == 0) {
            continue;
        }

        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            fprintf(stderr, "Listening socket error.\n");
            break;
        }

        if (!(pfd.revents & POLLIN)) {
            continue;
        }

        len = sizeof(cli);

        connfd = accept(sockfd, (SA*)&cli, &len);

        if (connfd < 0) {

            if (errno == EINTR) {
                continue;
            }

            char log_tmp[128];

            snprintf(log_tmp, sizeof(log_tmp),
                     "Client socket failed. errno %d\n",
                     errno);

            logc(LOG_ERROR, "%s", log_tmp);
            continue;
        }

        if (!server_running) {
            close(connfd);
            break;
        }

        if (auto_reload_conf) {
            confc(0);
        }

        pid_t pid = fork();

        if (pid < 0) {
            perror("fork");
            close(connfd);
            continue;
        }

        if (pid == 0) {

            /*
             * CHILD PROCESS
             */

            close(sockfd);

            signal(SIGTERM, SIG_DFL);
            signal(SIGINT, SIG_DFL);
            signal(SIGCHLD, SIG_DFL);

            memset(cip, 0, 16);

            inet_ntop(AF_INET,
                      &cli.sin_addr,
                      cip,
                      INET_ADDRSTRLEN);

            struct timeval tv;

            tv.tv_sec =
                serv_conf.keep_alive_timeout / 1000000;

            tv.tv_usec =
                serv_conf.keep_alive_timeout % 1000000;

            setsockopt(connfd, SOL_SOCKET,
                       SO_RCVTIMEO, &tv, sizeof(tv));

            handle_request(connfd, cip, NULL);

            shutdown(connfd, SHUT_RDWR);
            close(connfd);

            if (c_debug) {
                printf("Worker %ld exiting.\n",
                       (long)getpid());
                fflush(stdout);
            }

            _exit(EXIT_SUCCESS);
        }

        /*
         * PARENT PROCESS
         * Continue accepting connections.
         */

        close(connfd);
    }

    /*
     * SERVER SHUTDOWN
     */

    printf("Shutdown received. Cornelia HTTP exiting.\n");

    close(sockfd);

    server_running = 0;

    fflush(stdout);
}

int check_shutdown(int mode){

	FILE* fd;
	char buff[256];
	int ret=0;

	sprintf(buff,"%s/stat",getenv("CORNELIA_HOME"));
	if((fd=fopen(buff,"r+"))!=NULL){
	  if(mode){
	    	if(fgets(buff,256,fd)!=NULL){
	     		if(strstr(buff,"shutdown")!=NULL){
		      		ret=1;
	     		}
	    	}
	  }
	  else{
	    fprintf(fd,"running");
	    ret=0;
	 }
	 fclose(fd);
       }else logc(LOG_ERROR,"Bad check_shutdown() file open\n");

 return ret;
}

void confc(int init){

	struct stat attr;
	time_t f;

	if (stat(conf_file, &attr) == 0) {
	  f=attr.st_mtime;
	  if(init) {
	   conf_time=f;
	   return;
  	  }
	  if(conf_time < f){
	   reload_conf(conf_file, &serv_conf);
	   printf("%s reloaded\n", conf_file);
	   conf_time = (int)f;
	  }
	}

}

#endif

void logc(int type, const char* string, ...){
    char file[4096];
    const char *home = getenv("CORNELIA_HOME");
    if (!home) return;
    int n = snprintf(file, sizeof(file), "%s/%s", home,
                     type ? ERROR_LOG : ACCESS_LOG);
    if (n < 0 || (size_t)n >= sizeof(file)) return;
    FILE *fd = fopen(file, "a");
    if (fd) {
        va_list args;
        va_start(args, string);
        vfprintf(fd, string, args);
        va_end(args);
        fclose(fd);
    } else {
        fprintf(stderr, "Can't write logfile: %s\n", file);
    }
}

#ifndef _WIN32
int ip_to_domain(const char* ip, char* host) {

    struct sockaddr_storage sa;
    socklen_t sa_len;

    memset(&sa, 0, sizeof(sa));

    struct sockaddr_in *sa4 = (struct sockaddr_in *)&sa;
    if (inet_pton(AF_INET, ip, &sa4->sin_addr) == 1) {
        sa4->sin_family = AF_INET;
        sa_len = sizeof(struct sockaddr_in);
    }
    else {
        struct sockaddr_in6 *sa6 = (struct sockaddr_in6 *)&sa;
        if (inet_pton(AF_INET6, ip, &sa6->sin6_addr) == 1) {
            sa6->sin6_family = AF_INET6;
            sa_len = sizeof(struct sockaddr_in6);
        } else {
            fprintf(stderr, "Invalid IP address format: %s\n", ip);
            return EXIT_FAILURE;
        }
    }

    int ret = getnameinfo((struct sockaddr *)&sa, sa_len,
                          host, sizeof(host),
                          NULL, 0, 8);
    if (ret != 0) {
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}


void domain_to_ip(char* dest, const char* domain){

        struct hostent *host_info;
        struct in_addr *address;

        host_info = gethostbyname(domain);
        address = (struct in_addr *) (host_info->h_addr_list[0]);
        strcpy(dest, inet_ntoa(*address));
}

int proxy_connect(char* clientIP, int port){

    int status, client_fd;
    struct sockaddr_in serv_addr;

    if ((client_fd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
        fprintf(stderr,"proxy: Socket creation error \n");
        return -1;
    }

    serv_addr.sin_family = AF_INET;
    serv_addr.sin_port = htons(port);

    if (inet_pton(AF_INET, clientIP, &serv_addr.sin_addr)
        <= 0) {
        fprintf(stderr,
            "\nproxy: Invalid address/ Address not supported \n");
        return -1;
    }

    if ((status
         = connect(client_fd, (struct sockaddr*)&serv_addr,
                   sizeof(serv_addr)))
        < 0) {
        printf("\nConnection Failed \n");
        return -1;
    }

    return client_fd;
}



int p_ssl_write(void* ssl, const char* buffer, int len){

	int r = 0;
	#ifndef NO_SSL
	r=ssl_write(ssl,buffer,len);
	#else
	(void)ssl;
	(void)buffer;
	(void)len;
	#endif

  return r;
}

int p_ssl_read(void* ssl, char* buffer, int len){

	int r = 0;
	#ifndef NO_SSL
	r=ssl_read(ssl,buffer,len);
	#else
	(void)ssl;
	(void)buffer;
	(void)len;
	#endif

  return r;
}

int handle_proxy(int sockfd, http_request* request){

        int clientfd=0;
        char* tok;
        char buffer[BUFF_SIZE];
        char header[1024];
        char rem_host[256];
        int rem_port=0,r,n;
	char proxy_host[256];
	tls_client tlsc;
	char tport[8];
	char thost[256];
	int SSL=1;

	memset(&tlsc,0,sizeof(tls_client));
        memset(buffer,0,BUFF_SIZE);
        memset(header,0,1024);

        if(c_debug) printf("[handle_proxy]\n");

	char* head = get_header(request,"Host=");
	if(head==NULL){
	  return -1;
	}

        strcpy(buffer,head);
        tok = strtok(buffer,":");
        if(tok!=NULL){
                strcpy(rem_host,tok);
                tok=strtok(NULL,":");
		if(tok==NULL) rem_port=80;
		else rem_port = atoi(tok);
        }else {
	  	if(c_debug) printf("[exit_handle_proxy 1]\n");
		return -1;
	}
        n=0;
        memset(buffer,0,BUFF_SIZE);
        while(n<64){
                if(serv_conf.v_proxys[n]==NULL) break;
	        if(c_debug) printf("'%s' '%s':%d | '%s'\n", serv_conf.v_proxys[n]->host, serv_conf.v_proxys[n]->proxy_host,
			serv_conf.v_proxys[n]->proxy_port,rem_host);
    	            if(strcmp(rem_host,serv_conf.v_proxys[n]->host)==0 ||
                        strcmp("all", serv_conf.v_proxys[n]->host)==0) {
                        domain_to_ip(buffer,serv_conf.v_proxys[n]->proxy_host);
			strcpy(thost, serv_conf.v_proxys[n]->proxy_host);
	 		sprintf(tport,"%d",serv_conf.v_proxys[n]->proxy_port);
                        rem_port = serv_conf.v_proxys[n]->proxy_port;
			strcpy(proxy_host, serv_conf.v_proxys[n]->proxy_host);
			if(strcmp(serv_conf.v_proxys[n]->type,"http")==0) SSL=0;
                        break;
                }
                n++;
        }
	if(c_debug) printf("Proxy: %s %s mode:%s\n", thost, tport, (SSL==0?"http":"ssl"));
        if(strlen(buffer)==0) {
	  if(c_debug) printf("[exit_handle_proxy 2]\n");
	  return -1;
	}

	if(SSL) {
	  #ifndef NO_SSL
	  if(open_tls_socket(thost,tport,&tlsc)==-1){
	   logc(LOG_ERROR, "tls con failed: %s %s\n", buffer, tport);
	   free_client_socket(tlsc.ctx,tlsc.ssl);
	   if(c_debug) printf("[exit_handle_proxy 3]\n");
	   return -1;
	  }
	  #endif
	}
        else {
	  if((int)(clientfd = proxy_connect(buffer,rem_port))==-1) return -1;
	}

	strcat(request->request,"\n");

        if(!SSL) send(clientfd,request->request,strlen(request->request),0);
	else p_ssl_write(tlsc.ssl,request->request,strlen(request->request));

	if(c_debug) printf("\n");
        for(int i=0;i<request->headers_len; i++){
            if (!strncasecmp(request->headers[i], "Authorization=", 14) ||
                !strncasecmp(request->headers[i], "Proxy-Authorization=", 20)) continue;
                memset(buffer,0,BUFF_SIZE);
		if(strstr(request->headers[i],"Connection=")!=NULL){
                  sprintf(buffer,"Connection: close\n");
		}
		else if(strstr(request->headers[i],"Host=")!=NULL){
		  if(strcmp(tport,"80")!=0){
                    sprintf(buffer,"Host: %s:%s\n", proxy_host, tport);
		  }else{
                    sprintf(buffer,"Host: %s\n", proxy_host);
		  }
		}else{
                  sprintf(buffer,"%s\n",str_replace(request->headers[i],"=",": "));
		}
		if(c_debug) printf("%s", buffer);

		if(!SSL) send(clientfd,buffer,strlen(buffer),0);
	        else {
		  r=p_ssl_write(tlsc.ssl,buffer,strlen(buffer));
		}
        }

        if(!SSL) send(clientfd,"\n\n",2,0);
	else p_ssl_write(tlsc.ssl,"\n\n",2);

	if(!SSL){
          while((r=read(clientfd,buffer,256))>0){
	    r=send(sockfd,buffer,r,0);
          }
	}else{
	  while((r=p_ssl_read(tlsc.ssl,buffer,256))>0){
	    r=send(sockfd,buffer,r,0);
	  }
	}

	if(SSL) {
	  #ifndef NO_SSL
	  free_client_socket(tlsc.ctx,tlsc.ssl);
	  #endif
	}
        else close(clientfd);

	if(c_debug) printf("[exit_handle_proxy]\n");

        return 0;
}


#endif

int get_file_size(const http_request* request){

        FILE *fd;
        int   size=-1;
        char  tmp[4096];
        sprintf(tmp,"%s%s%s",&request->virtual_path[0],&request->path[0],&request->file[0]);

	 if((fd=fopen(tmp,"rb"))!=NULL){
           fseek(fd,0L,SEEK_END);
           size = ftell(fd);
           fseek(fd,0L,SEEK_SET);
           fclose(fd);
        }

return size;
}

/* Both transports use the socket receive timeout. SSL_read also consumes
 * already decrypted bytes; polling the raw TLS socket can miss those bytes.
 * 0 means an empty HTTP line; -1 means EOF, timeout or malformed line. */
static int read_http_line(const http_request* request, char* buffer, int len){
    int n = 0;
    char c;
    if (len < 2) return -1;
    buffer[0] = '\0';
    for (;;) {
        int r = socket_read(request, &c, 1);
        if (r != 1) return -1;
        if (c == '\r') {
            if (socket_read(request, &c, 1) != 1 || c != '\n') return -1;
            buffer[n] = '\0';
            return n;
        }
        if (c == '\n') {
            buffer[n] = '\0';
            return n;
        }
        if (n >= len - 1 || c == '\0') return -1;
        buffer[n++] = c;
    }
}

int readline_ssl(const http_request* request, char* buffer, int len){
    return read_http_line(request, buffer, len);
}

int readline(const http_request* request, char* buffer, int len){
    return read_http_line(request, buffer, len);
}

int socket_read(const http_request* request, char* buffer, int len){
    if (request->cSSL == NULL) {
        int r;
#ifdef _WIN32
        do { r = corny_win_recv(request->sockfd, buffer, len); } while (r < 0 && errno == EINTR);
#else
        do { r = read(request->sockfd, buffer, len); } while (r < 0 && errno == EINTR);
#endif
        return r;
    }
#ifndef NO_SSL
    SSL *ssl = (SSL *)request->cSSL;
    for (;;) {
        ERR_clear_error();
        errno = 0;
        int r = SSL_read(ssl, buffer, len);
        if (r > 0) return r;
        int err = SSL_get_error(ssl, r);
        if (err == SSL_ERROR_ZERO_RETURN) return 0;
        if (err == SSL_ERROR_SYSCALL && errno == EINTR) continue;
        /* WANT_READ/WRITE on these blocking sockets indicates a timeout.
         * Do not spin or treat it as the end of the HTTP headers. */
        return -1;
    }
#else
    return -1;
#endif
}

int socket_write(const http_request* request, const char* buffer, int len){
    int sent = 0;
    while (sent < len) {
        int r;
        if (request->cSSL == NULL) {
#ifdef _WIN32
            r = corny_win_send(request->sockfd, buffer + sent, len - sent);
#else
            r = write(request->sockfd, buffer + sent, len - sent);
#endif
            if (r < 0 && errno == EINTR) continue;
        } else {
#ifndef NO_SSL
            SSL *ssl = (SSL *)request->cSSL;
            ERR_clear_error();
            errno = 0;
            r = SSL_write(ssl, buffer + sent, len - sent);
            if (r <= 0) {
                int err = SSL_get_error(ssl, r);
                if (err == SSL_ERROR_SYSCALL && errno == EINTR) continue;
                return -1;
            }
#else
            return -1;
#endif
        }
        if (r <= 0) return -1;
        sent += r;
    }
    return sent;
}

/* Error replies are fully framed but deliberately terminate persistence. */
static void send_error_page(http_response* response, char* code, const char* body){
    char buffer[8192];
    strcpy(response->request->connection, "close");
    response->content_length = strlen(body);
    strcpy(response->content_type, "text/html");
    get_head(response, buffer, code, 0, 0);
    strcat(buffer, "\r\n");
    if (socket_write(response->request, buffer, strlen(buffer)) < 0) return;
    if (strcmp(response->request->method, HTTP_HEAD))
        socket_write(response->request, body, response->content_length);
}

void send_bad_request(http_response* response, char* code){
    send_error_page(response, code, bad_request);
}

void send_bad_request2(http_request* request){
    http_response response;
    memset(&response, 0, sizeof(response));
    response.request = request;
    send_error_page(&response, D_404_NOT_FOUND, bad_request);
}

void send_forbidden(http_request* request){
    http_response response;
    memset(&response, 0, sizeof(response));
    response.request = request;
    send_error_page(&response, D_403_FORBIDDEN, forbidden);
}

void send_internal_error(http_response* response){
    send_error_page(response, D_500_INTERNAL_SERVER_ERROR, internal_server_error);
}

void send_internal_error2(http_request* request){
    http_response response;
    memset(&response, 0, sizeof(response));
    response.request = request;
    send_error_page(&response, D_500_INTERNAL_SERVER_ERROR, internal_server_error);
}

#ifndef _WIN32
/* Limit listing memory independently of the size of the directory. */
#define MAX_DIRECTORY_HTML (1024U * 1024U)

typedef struct {
    char *data;
    size_t len;
    size_t capacity;
} directory_page;

static int page_append(directory_page *page, const char *text, size_t count) {
    if (count > MAX_DIRECTORY_HTML - page->len) return -1;
    size_t needed = page->len + count + 1;
    if (needed > page->capacity) {
        size_t capacity = page->capacity ? page->capacity : 4096;
        while (capacity < needed) capacity *= 2;
        if (capacity > MAX_DIRECTORY_HTML + 1) capacity = MAX_DIRECTORY_HTML + 1;
        char *next = realloc(page->data, capacity);
        if (!next) return -1;
        page->data = next;
        page->capacity = capacity;
    }
    memcpy(page->data + page->len, text, count);
    page->len += count;
    page->data[page->len] = '\0';
    return 0;
}

static int page_text(directory_page *page, const char *text) {
    return page_append(page, text, strlen(text));
}

/* Escape text both in HTML content and in quoted link attributes. */
static int page_html(directory_page *page, const char *text) {
    while (*text) {
        const char *replacement = NULL;
        switch (*text) {
            case '&': replacement = "&amp;"; break;
            case '<': replacement = "&lt;"; break;
            case '>': replacement = "&gt;"; break;
            case '"': replacement = "&quot;"; break;
            case '\'': replacement = "&#39;"; break;
        }
        if (replacement ? page_text(page, replacement) : page_append(page, text, 1))
            return -1;
        ++text;
    }
    return 0;
}

/* The existing request parser accepts only ordinary unescaped URL paths.
 * Display other filesystem names as text instead of making invalid links. */
static int listing_linkable(const char *name) {
    for (; *name; ++name) {
        unsigned char c = (unsigned char)*name;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || strchr("-._~!$&'()*+,;=:@", c)))
            return 0;
    }
    return 1;
}

static int listing_entry(directory_page *page, const char *base,
                         const char *name, int is_dir) {
    int link = listing_linkable(name);
    if (link && (page_text(page, "<a href=\"") || page_html(page, base) ||
                 page_html(page, name) ||
                 (is_dir && page_text(page, "/")) || page_text(page, "\">")))
        return -1;
    if (page_text(page, is_dir ? "<img src=\"/res/folder.gif\" alt=\"\"> " :
                                "<img src=\"/res/text.gif\" alt=\"\"> ") ||
        page_html(page, name) || (is_dir && page_text(page, "/")) ||
        (link && page_text(page, "</a>")) || page_text(page, "<br/>\n"))
        return -1;
    return 0;
}

void send_list_dir(http_request* request) {
    char directory[MAX_FILE_PATH], base[sizeof(request->auth_target) + 2];
    int n = snprintf(directory, sizeof(directory), "%s/%s%s%s",
                     serv_conf.workdir, request->virtual_path,
                     request->path, request->file);
    if (n < 0 || (size_t)n >= sizeof(directory)) {
        send_bad_request2(request);
        return;
    }
    size_t target_len = strlen(request->auth_target);
    if (!target_len) {
        send_bad_request2(request);
        return;
    }
    n = snprintf(base, sizeof(base), "%s%s", request->auth_target,
                 request->auth_target[target_len - 1] == '/' ? "" : "/");
    if (n < 0 || (size_t)n >= sizeof(base)) {
        send_bad_request2(request);
        return;
    }
    DIR *dp = opendir(directory);
    if (!dp) {
        send_bad_request2(request);
        return;
    }

    directory_page page = {0};
    int failed = page_text(&page, "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\">"
             "<title>Index of ") || page_html(&page, base) ||
             page_text(&page, "</title></head><body><h1>Index of ") ||
             page_html(&page, base) || page_text(&page, "</h1>\n");
    if (!failed && strcmp(base, "/")) {
        /* Absolute parent link works even when the incoming URL lacked '/'. */
        char parent[sizeof(base)];
        memcpy(parent, base, strlen(base) + 1);
        parent[strlen(parent)-1] = '\0';
        char *slash = strrchr(parent, '/');
        if (slash) slash[1] = '\0';
        failed = page_text(&page, "<a href=\"") || page_html(&page, parent) ||
                 page_text(&page, "\"><img src=\"/res/back.gif\" alt=\"\"> ..</a><br/>\n");
    }

    /* Preserve directory-first ordering without storing file-name arrays. */
    for (int pass = 0; !failed && pass < 2; ++pass) {
        if (pass) rewinddir(dp);
        for (;;) {
            errno = 0;
            struct dirent *entry = readdir(dp);
            if (!entry) {
                if (errno) failed = 1;
                break;
            }
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            struct stat st;
            if (fstatat(dirfd(dp), entry->d_name, &st, AT_SYMLINK_NOFOLLOW)) continue;
            int is_dir = S_ISDIR(st.st_mode);
            if ((!is_dir && !S_ISREG(st.st_mode)) || (pass == 0) != is_dir) continue;
            if (listing_entry(&page, base, entry->d_name, is_dir)) {
                failed = 1;
                break;
            }
        }
    }
    closedir(dp);
    if (!failed) failed = page_text(&page, "</body></html>");
    if (failed) {
        free(page.data);
        send_internal_error2(request);
        return;
    }

    strcpy(request->connection, "close");
    char header[512];
    n = snprintf(header, sizeof(header),
        "%s 200 OK\r\nConnection: close\r\nContent-Type: text/html; charset=utf-8\r\n"
        "Content-Length: %zu\r\n%s\r\n", request->httpv, page.len,
        request->authenticated_realm ? "Cache-Control: private, no-store\r\n" : "");
    if (n > 0 && (size_t)n < sizeof(header) &&
        socket_write(request, header, n) == n && strcmp(request->method, HTTP_HEAD))
        (void)socket_write(request, page.data, (int)page.len);
    free(page.data);
}

#endif

int find_default_page(http_request* request){

	if(strstr(request->method,HTTP_PUT)!=NULL) return 1;

	char* ptr;
	char fi[4096];
	char tmp[strlen(&serv_conf.default_page[0])+1];
	int found=0;


	strcpy(tmp,&serv_conf.default_page[0]);
	ptr=strtok(tmp,",");
	if(ptr!=NULL){
 	  sprintf(fi, "%s/%s%s%s", &serv_conf.workdir[0], &request->virtual_path[0], &request->path[0], ptr);
	  if(file_exists(fi)) {
	   strcpy(&request->file[0],ptr);
	   return 1;
	  }
	}
	while((ptr=strtok(NULL,","))!=NULL){
	 sprintf(fi, "%s/%s%s%s", &serv_conf.workdir[0], &request->virtual_path[0], &request->path[0],ptr);
	  if(file_exists(fi)) {
	   strcpy(&request->file[0],ptr);
	   return 1;
	  }
	}


 return found;
}

char* get_content_type(char* file, char* ct) {
    const char *ext = strrchr(file, '.');
    if (ext) {
        if (!strcmp(ext, ".js")) {
            strcpy(ct, "text/javascript");
            return ct;
        }
        for (size_t i = 0; i < MAX_CONTENT_TYPES && serv_conf.content_types[i]; ++i) {
            if (!strcmp(serv_conf.content_types[i]->file_ext, ext)) {
                strcpy(ct, serv_conf.content_types[i]->content_type);
                return ct;
            }
        }
    }
    strcpy(ct, "text/html");
    return ct;
}


char* get_head(http_response* response, char* head, char* code, int skipcl, int skipct){

	char tmp[8192];
	char date[64];

	head[0] = '\0';
	memset(date,0,64);

	get_formated_date(date,64);

	sprintf(tmp,"%s %s\r\n", response->request->httpv, code);
	strcat(head,tmp);
	sprintf(tmp,"Server: %s\r\n", &serv_conf.server_name[0]);
	strcat(head,tmp);
	sprintf(tmp,"Date: %s\r\n", date);
	strcat(head,tmp);
	sprintf(tmp,"Allow: %s,%s,%s,%s", HTTP_GET,HTTP_HEAD,HTTP_POST,HTTP_OPTIONS);
	if(strcmp(serv_conf.allow_put,"yes")==0) {
	  strcat(tmp,",");
	  strcat(tmp, HTTP_PUT);
	}
	if(strcmp(serv_conf.allow_put,"yes")==0) {
	  strcat(tmp,",");
	  strcat(tmp, HTTP_PUT);
	}
	if(strcmp(serv_conf.allow_delete,"yes")==0) {
	  strcat(tmp,",");
	  strcat(tmp, HTTP_DELETE);
	}
	strcat(tmp,"\r\n");
	strcat(head,tmp);
	if (ACAOrigin) {
        const char *p = ACAOrigin;
        while (*p) {
            const char *end = strchr(p, '\n');
            size_t len = end ? (size_t)(end - p) : strlen(p);
            if (len && p[len - 1] == '\r') len--;
            if (len) {
                strncat(head, p, len);
                strcat(head, "\r\n");
            }
            if (!end) break;
            p = end + 1;
        }
    }
	if(!skipct){
	  sprintf(tmp,"%s: %s\r\n", "Content-Type", &response->content_type[0]);
	  strcat(head,tmp);
	}
	if(!skipcl){
	  sprintf(tmp,"%s: %d\r\n", "Content-Length", response->content_length);
	  strcat(head,tmp);
	}
	sprintf(tmp,"%s: %s\r\n", "Connection", response->request->connection[0] ? response->request->connection : "close");
	strcat(head,tmp);
    if (response->request->authenticated_realm) strcat(head, "Cache-Control: private, no-store\r\n");

 return head;
}

/*
 * CGI response pipeline:
 * parse CGI headers -> (optional) one gzip stream -> HTTP chunk framing.
 * All writes still go through socket_write(), including TLS connections.
 */
static int socket_write_all(http_request *request, const void *data, size_t len) {
    const char *p = data;
    while (len) {
        int want = len > INT_MAX ? INT_MAX : (int)len;
        int n = socket_write(request, p, want);
        if (n < 0 && errno == EINTR && request->cSSL == NULL) continue;
        if (n <= 0 || n > want) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int cgi_text(http_request *request, const char *text) {
    return socket_write_all(request, text, strlen(text));
}

#ifndef _WIN32
static int cgi_header(http_request *request, const char *name, const char *value) {
    return cgi_text(request, name) || cgi_text(request, ": ") ||
           cgi_text(request, value) || cgi_text(request, "\r\n") ? -1 : 0;
}

static int send_chunk(http_request *request, const void *data, size_t len,
                      int chunked) {
    if (!len) return 0;
    if (!chunked) return socket_write_all(request, data, len);
    char line[32];
    int n = snprintf(line, sizeof(line), "%zX\r\n", len);
    if (n < 0 || (size_t)n >= sizeof(line)) return -1;
    return socket_write_all(request, line, (size_t)n) ||
           socket_write_all(request, data, len) ||
           cgi_text(request, "\r\n") ? -1 : 0;
}

static int stream_cgi_body(int fd, http_request *request, z_stream *zs,
                           int chunked, int suppress_body) {
    unsigned char input[CHUNK_SIZE], output[CHUNK_SIZE];
    for (;;) {
        ssize_t r;
        do { r = read(fd, input, sizeof(input)); } while (r < 0 && errno == EINTR);
        if (r < 0) return -1;
        size_t n = (size_t)r;
        int eof = r == 0;
        if (!suppress_body) {
            if (!zs) {
                if (send_chunk(request, input, n, chunked)) return -1;
            } else {
                zs->next_in = input;
                zs->avail_in = (uInt)n;
                do {
                    zs->next_out = output;
                    zs->avail_out = sizeof(output);
                    int rc = deflate(zs, eof ? Z_FINISH : Z_NO_FLUSH);
                    if (rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR)
                        return -1;
                    size_t produced = sizeof(output) - zs->avail_out;
                    if (send_chunk(request, output, produced, chunked)) return -1;
                    if (rc == Z_STREAM_END)
                        return chunked ? cgi_text(request, "0\r\n\r\n") : 0;
                    if (rc == Z_BUF_ERROR && (eof || zs->avail_in)) return -1;
                } while (zs->avail_in || zs->avail_out == 0 || eof);
            }
        }
        if (eof) break;
    }
    return chunked && !suppress_body ? cgi_text(request, "0\r\n\r\n") : 0;
}

#endif

static int cgi_token_char(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || (c && strchr("!#$%&'*+-.^_`|~", c));
}

#ifndef _WIN32
/* Read a CGI header line without consuming any bytes of the body.
 * Accept LF or CRLF; reject oversized lines and embedded control characters.
 */
static int cgi_read_byte(int fd) {
    unsigned char c;
    ssize_t r;
    do { r = read(fd, &c, 1); } while (r < 0 && errno == EINTR);
    return r == 1 ? c : -1;
}

static int cgi_read_line(int fd, char *line, size_t capacity) {
    size_t n = 0;
    int c;
    while ((c = cgi_read_byte(fd)) >= 0) {
        if (c == '\n') {
            line[n] = '\0';
            return 0;
        }
        if (c == '\r') {
            if (cgi_read_byte(fd) != '\n') return -1;
            line[n] = '\0';
            return 0;
        }
        if ((c < 32 && c != '\t') || c == 127 || n + 1 >= capacity)
            return -1;
        line[n++] = (char)c;
    }
    return -1;
}

#endif

static int cgi_named_token(const char *list, const char *name) {
    size_t len = strlen(name);
    while (*list) {
        while (*list == ' ' || *list == '\t' || *list == ',') list++;
        const char *start = list;
        while (*list && *list != ',') list++;
        const char *end = list;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
        if ((size_t)(end - start) == len && !strncasecmp(start, name, len))
            return 1;
    }
    return 0;
}

#ifndef _WIN32
static int cgi_hop_header(const char *name) {
    static const char *const blocked[] = {
        "Content-Length", "Connection", "Keep-Alive", "Proxy-Connection",
        "Transfer-Encoding", "TE", "Trailer", "Upgrade", "Server", "Date", NULL
    };
    for (int i = 0; blocked[i]; i++)
        if (!strcasecmp(name, blocked[i])) return 1;
    return 0;
}

/* Return -2 if no response has been sent yet, -1 on a streaming failure.
 * fd is borrowed: the caller remains responsible for closing it.
 */
int write_chunked(int fd, http_request *request, int gzip) {
    char storage[32768], line[8192], date[64] = {0}, status_line[256];
    char *names[128], *values[128];
    size_t used = 0, count = 0;
    const char *status = NULL;
    int code = 200, ret = -2, has_type = 0, has_encoding = 0, location = 0;
    int zinit = 0;
    z_stream zs = {0};
    for (;;) {
        if (cgi_read_line(fd, line, sizeof(line))) goto done;
        if (!line[0]) break;
        size_t len = strlen(line) + 1;
        if (count == sizeof(names)/sizeof(names[0]) || len > sizeof(storage)-used)
            goto done;
        char *name = storage + used;
        memcpy(name, line, len);
        used += len;
        char *value = strchr(name, ':');
        if (!value || value == name) goto done;
        *value++ = '\0';
        for (const char *p = name; *p; p++)
            if (!cgi_token_char((unsigned char)*p)) goto done;
        while (*value == ' ' || *value == '\t') value++;
        char *end = value + strlen(value);
        while (end > value && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
        if (!strcasecmp(name, "Status")) {
            if (status || strlen(value) < 3 || strlen(value) > 200 ||
                value[0] < '2' || value[0] > '5' ||
                value[1] < '0' || value[1] > '9' ||
                value[2] < '0' || value[2] > '9' ||
                (value[3] && value[3] != ' ')) goto done;
            status = value;
            code = atoi(value);
        } else {
            /* CGI must emit an unframed entity body; don't re-chunk framed data. */
            if (!strcasecmp(name, "Transfer-Encoding")) goto done;
            names[count] = name;
            values[count++] = value;
        }
    }

    /* Read connection-specific options before the ordinary header filtering. */
    for (size_t i = 0; i < count; i++) {
        if (cgi_hop_header(names[i])) continue;
        int skip = 0;
        for (size_t j = 0; j < count; j++)
            if (!strcasecmp(names[j], "Connection") &&
                cgi_named_token(values[j], names[i])) skip = 1;
        if (skip) {
            /* Removing representation metadata could corrupt the response. */
            if (!strcasecmp(names[i], "Content-Encoding") ||
                !strcasecmp(names[i], "Content-Type")) goto done;
            continue;
        }
        if (!strcasecmp(names[i], "Content-Type")) has_type = 1;
        if (!strcasecmp(names[i], "Content-Encoding") ||
            !strcasecmp(names[i], "Content-Range")) has_encoding = 1;
        if (!strcasecmp(names[i], "Location")) location = 1;
    }
    if (!status) {
        status = location ? "302 Found" : "200 OK";
        code = location ? 302 : 200;
    }
    int head = !strcmp(request->method, HTTP_HEAD);
    int no_entity = code == 204 || code == 205 || code == 304;
    int suppress = head || no_entity;
    int http11 = !strcmp(request->httpv, "HTTP/1.1");
    int chunked = http11 && !suppress;
    int can_gzip = !no_entity && !has_encoding && code != 206;
    gzip = gzip && can_gzip;
    if (!http11) strcpy(request->connection, "close");

    if (gzip && !suppress) {
        if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED,
                         MAX_WBITS + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK)
            goto done;
        zinit = 1;
    }

    /* All validation and compression initialization precede the status line. */
    ret = -1;
    int n = snprintf(status_line, sizeof(status_line), "%s %s%s\r\n",
                     http11 ? "HTTP/1.1" : "HTTP/1.0", status,
                     status[3] ? "" : " ");
    if (n < 0 || (size_t)n >= sizeof(status_line) || cgi_text(request, status_line))
        goto done;
    get_formated_date(date, sizeof(date));
    if ((request->authenticated_realm && cgi_header(request, "Cache-Control", "private, no-store")) ||
        cgi_header(request, "Server", serv_conf.server_name) ||
        cgi_header(request, "Date", date) ||
        cgi_header(request, "Connection",
                   !strcasecmp(request->connection, "keep-alive") ? "keep-alive" : "close"))
        goto done;

    /* Keep Cornelia's configured CORS headers, using proper CRLF endings. */
    const char *p = ACAOrigin;
    while (p && *p) {
        const char *end = strchr(p, '\n');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len && p[len-1] == '\r') len--;
        if (len && (socket_write_all(request, p, len) || cgi_text(request, "\r\n")))
            goto done;
        if (!end) break;
        p = end + 1;
    }
    for (size_t i = 0; i < count; i++) {
        if (cgi_hop_header(names[i])) continue;
        int skip = 0;
        for (size_t j = 0; j < count; j++)
            if (!strcasecmp(names[j], "Connection") &&
                cgi_named_token(values[j], names[i])) skip = 1;
        if (!skip && cgi_header(request, names[i], values[i])) goto done;
    }
    if (!has_type && !no_entity && cgi_header(request, "Content-Type", "text/plain"))
        goto done;
    if (can_gzip && cgi_header(request, "Vary", "Accept-Encoding")) goto done;
    if (gzip && cgi_header(request, "Content-Encoding", "gzip")) goto done;
    if (chunked && cgi_header(request, "Transfer-Encoding", "chunked")) goto done;
    if (code == 205 && cgi_header(request, "Content-Length", "0")) goto done;
    if (cgi_text(request, "\r\n")) goto done;
    ret = stream_cgi_body(fd, request, zinit ? &zs : NULL, chunked, suppress);
done:
    if (zinit) deflateEnd(&zs);
    if (ret) strcpy(request->connection, "close");
    return ret;
}

#endif

static void cgi_error(http_request *request, const char *status) {
    char header[256];
#ifdef _WIN32
    const char *body = "HTTP request rejected.\n";
#else
    const char *body = "CGI request failed.\n";
#endif
    strcpy(request->connection, "close");
    int n = snprintf(header, sizeof(header),
        "%s %s\r\nConnection: close\r\nContent-Type: text/plain\r\n"
        "Content-Length: %zu\r\n%s\r\n",
        !strcmp(request->httpv, "HTTP/1.1") ? "HTTP/1.1" : "HTTP/1.0",
        status, strlen(body),
        !strncmp(status, "405 ", 4) ? "Allow: GET, HEAD, OPTIONS\r\n" : "");
    if (n > 0 && (size_t)n < sizeof(header) &&
        !socket_write_all(request, header, (size_t)n) &&
        strcmp(request->method, HTTP_HEAD))
        cgi_text(request, body);
}

#ifndef _WIN32
int exec_cgi(http_response *response, const char *exe_ptr) {
    http_request *request = response->request;
    char file_path[MAX_FILE_PATH];
    int pipefd[2];
    int n = snprintf(file_path, sizeof(file_path), "%s%s%s",
                     request->virtual_path, request->path, request->file);
    if (!exe_ptr || n < 0 || (size_t)n >= sizeof(file_path)) {
        cgi_error(request, "500 Internal Server Error");
        return -1;
    }

    const char *executable = !strcmp(exe_ptr, "[shell]") ? file_path : exe_ptr;
    /* Preserve Cornelia's existing interpreter argv convention. */
    char *argv[] = {file_path, NULL};

    /* The request is already buffered by Cornelia. A temporary file provides
     * CGI stdin with EOF and prevents a two-pipe deadlock on large POSTs.
     */
    size_t body_len = request->post_data && request->post_data_len > 0
                      ? (size_t)request->post_data_len : 0;
    FILE *input = body_len ? tmpfile() : fopen("/dev/null", "rb");
    if (!input) {
        cgi_error(request, "500 Internal Server Error");
        return -1;
    }
    if ((body_len && (fwrite(request->post_data, 1, body_len, input) != body_len ||
                      fflush(input) || fseek(input, 0, SEEK_SET))) || pipe(pipefd)) {
        fclose(input);
        cgi_error(request, "500 Internal Server Error");
        return -1;
    }

    int input_fd = fileno(input);
    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        if (dup2(input_fd, STDIN_FILENO) < 0 ||
            dup2(pipefd[1], STDOUT_FILENO) < 0) _exit(127);
        if (input_fd > STDERR_FILENO) close(input_fd);
        if (pipefd[1] > STDERR_FILENO) close(pipefd[1]);
        if (request->sockfd > STDERR_FILENO) close(request->sockfd);
        /* stderr is left separate from the HTTP response. */
        execve(executable, argv, response->envp);
        _exit(127);
    }
    fclose(input);
    close(pipefd[1]);
    if (pid < 0) {
        close(pipefd[0]);
        cgi_error(request, "500 Internal Server Error");
        return -1;
    }

    int ret = write_chunked(pipefd[0], request, accept_encoding(request, "gzip"));
    close(pipefd[0]);
    if (ret) kill(pid, SIGKILL); /* Do not wait on a broken output pipe. */
    int child_status = 0;
    pid_t waited;
    do { waited = waitpid(pid, &child_status, 0); } while (waited < 0 && errno == EINTR);
    if (ret == -2) cgi_error(request, "502 Bad Gateway");
    if (ret || (waited == pid &&
                (!WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0))) {
        strcpy(request->connection, "close");
        return -1;
    }
    return 0;
}

#endif

int write_plain_file(const http_response* response, int len, char* path, char* fil){
    char file[MAX_FILE_PATH];
    unsigned char buffer[16384];
    int n = snprintf(file, sizeof(file), "%s%s%s", response->request->virtual_path, path, fil);
    if (n < 0 || (size_t)n >= sizeof(file) || len < 0) return -1;
    FILE *fd = fopen(file, "rb");
    if (!fd) return -1;
    /* get_head has already written the advertised length. Never transmit
     * more than that length, even if the file grows during the response. */
    int remaining = len;
    int result = -1;
    if (socket_write(response->request, "\r\n", 2) != 2) goto done;
    while (remaining > 0) {
        size_t want = (size_t)remaining < sizeof(buffer) ? (size_t)remaining : sizeof(buffer);
        size_t count = fread(buffer, 1, want, fd);
        if (!count || socket_write(response->request, (const char*)buffer, (int)count) != (int)count)
            goto done;
        remaining -= (int)count;
    }
    result = 0;
done:
    fclose(fd);
    return result;
}

char* getExecutable(const char* file){

	int n = 0;
	while(1){
	  if(serv_conf.exec_c[n]==NULL) break;
	  if( strstr( file,&serv_conf.exec_c[n]->ext[0]) !=NULL){
	   return &serv_conf.exec_c[n]->exec[0];
	  }
	  n++;
	}

 return NULL;
}

#ifndef _WIN32
/* Append trusted authentication metadata to the CGI environment. */
static int append_cgi_auth(http_response* response, const char* remote_user) {
    if (!remote_user[0]) return 0;
    size_t n = 0;
    while (n < MAX_ENV_VARS && response->envp[n]) n++;
    if (n + 2 >= MAX_ENV_VARS) return -1;

    char* user = malloc(sizeof("REMOTE_USER=") + strlen(remote_user));
    char* type = strdup("AUTH_TYPE=Basic");
    if (!user || !type) {
        free(user);
        free(type);
        return -1;
    }
    sprintf(user, "REMOTE_USER=%s", remote_user);
    response->envp[n++] = user;
    response->envp[n++] = type;
    response->envp[n] = NULL;
    return 0;
}

int allow_rest_path(const char* path){

	char* ptr;
	char copy[256];
	int ret = 0;

	memset(copy,0,256);
	if(c_debug) printf("allow rest %s %s\n",path,serv_conf.rest_path);

	strcpy(copy,serv_conf.rest_path);
	ptr=strtok(copy,",");

	while(ptr!=NULL){
	  if(strcmp(ptr,path)==0 || strcmp(ptr,"*")==0) {
	    ret=1;
	    break;
	  }
	  ptr=strtok(NULL,",");
	}

	if(c_debug) printf("%s\n", ret==1?"OK":"FAIL");

  return ret;
}


void doPut(http_response* response){

	char file_path[MAX_FILE_PATH];
	char head[8192];
	int r = 0;
	FILE* fd;

	if(c_debug) printf("[doPut]\n");
	if(!allow_rest_path(response->request->path)){
	  send_forbidden(response->request);
	  return;
	}

	sprintf(file_path,"%s%s%s",
		response->request->virtual_path,response->request->path,response->request->file);
	if(file_path[strlen(file_path)-1]=='/') file_path[strlen(file_path)-1] = '\0';
	if((fd=fopen(file_path,"wb"))!=NULL){
          r=fwrite(response->request->post_data,1,response->request->post_data_len,fd);
	  if(r<response->request->post_data_len){
	    printf("Bad Post data length\n");
	  }
	  fclose(fd);
	  response->content_length = 0;
          get_head(response,head,D_200_OK, 0,0);
          strcat(head,"\r\n");
          if (socket_write(response->request,head,strlen(head)) < 0)
              strcpy(response->request->connection, "close");
	}else{
	 send_forbidden(response->request);
	}

	if(c_debug) printf("[end doPut]\n");
}

void doDelete(http_response* response){

        char file_path[MAX_FILE_PATH];
        char head[8192];

        if(c_debug) printf("[doDelete]\n");
	if(!allow_rest_path(response->request->path)){
	  send_forbidden(response->request);
	  return;
	}

        sprintf(file_path,"%s%s%s",
                response->request->virtual_path,response->request->path,response->request->file);
        if(file_path[strlen(file_path)-1]=='/') file_path[strlen(file_path)-1] = '\0';
	if(remove(file_path)!=0){
	  send_forbidden(response->request);
	}else{
	  response->content_length = 0;
          get_head(response,head,D_200_OK, 0,0);
          strcat(head,"\r\n");
          if (socket_write(response->request,head,strlen(head)) < 0)
              strcpy(response->request->connection, "close");
	}

        if(c_debug) printf("[exit doDelete]\n");
}

int doHead(http_response* response){

	char buffer[8192];

	if(c_debug) printf("[do head]\n");
	get_head(response, buffer, D_200_OK, 0,0);
	strcat(buffer,"\r\n");
        int result = socket_write(response->request,buffer,strlen(buffer));
        if (result < 0) strcpy(response->request->connection, "close");
        return result;

}

int doOptions(http_response* response){

	char buffer[8192];

	if(c_debug) printf("[do options]\n");
	get_head(response, buffer, D_204_NO_CONTENT, 1,0);
	strcat(buffer,"\r\n");
        int result = socket_write(response->request,buffer,strlen(buffer));
        if (result < 0) strcpy(response->request->connection, "close");
        return result;

}


void exec_response(http_request *request){

	char tmp[8192];
	char ext[128];
	char* exe_ptr;
	http_response response;
	memset(&response,0,sizeof(http_response));
	response.envp[0]=NULL;
	response.request=request;

    if(strcmp(request->method,HTTP_PUT)!=0) response.content_length = get_file_size(request);
	strcpy(&response.content_type[0],get_content_type(&request->file[0], &ext[0]));

	if(c_debug) printf("[content-length read]\n");
	if(c_debug) fprintf(stdout,"[%s]\n",response.request->method);

	if(response.content_length<0 && strstr(request->method,HTTP_PUT)==NULL){
	  send_bad_request(&response, D_404_NOT_FOUND);
	}else{
	  parse_env(&response);
	  if (append_cgi_auth(&response, request->authenticated_user) != 0) {
	    send_internal_error(&response);
	    free_response(&response);
	    return;
	  }
	  if(strcmp(response.request->method,HTTP_PUT)==0 &&
		strcmp(serv_conf.allow_put,"yes")==0){
	   doPut(&response);
	  }else if(strcmp(response.request->method,HTTP_DELETE)==0 &&
		strcmp(serv_conf.allow_delete,"yes")==0){
	   doDelete(&response);
	  }else if(strcmp(response.request->method,HTTP_OPTIONS)==0){
	   doOptions(&response);
	  }else if((exe_ptr=getExecutable(request->file)) != NULL){
	    exec_cgi(&response, exe_ptr);
	  }else if(strcmp(response.request->method,HTTP_HEAD)==0){
	   doHead(&response);
	  }else if(strcmp(response.request->method,HTTP_POST)==0){
	    cgi_error(request, "405 Method Not Allowed");
	  }else{
	    get_head(&response,&tmp[0], D_200_OK, 0,0);
	    if (socket_write(request, tmp, strlen(tmp)) < 0 ||
                write_plain_file(&response, response.content_length,
                    request->path, request->file) < 0) {
                /* A response has started; do not send a second status line. */
                strcpy(request->connection, "close");
            }
	  }
	}
	free_response(&response);

}

#endif

int handle_user_enpoints(http_request* request){

	int res=0;
	int n=0;
	char* tmp;
	char* origins = (char*)malloc(4096);
	user_endpoint* uep;

	if(c_debug) printf("[parse uep] %s\n",request->path);
	tmp = (char*)malloc(4096);
	sprintf(tmp,"%s%s", &request->path[0], request->file);
	while((uep=serv_conf.uep[n++])!=NULL){
	  if(strcmp(tmp,uep->endpoint)==0){
	    if(c_debug) printf("[start uep]\n");
	    if(c_debug) printf("eup:%s %s\n", tmp, uep->endpoint);
	    socket_write(request,"HTTP/1.1 200 OK\n",16);
	    socket_write(request,"Server: Cornelia\n",17);
	    socket_write(request,"Connection: close\n",18);
	  printf("2\n");

	    if(strlen(ACAOrigin)>0){
	     sprintf(origins,"%s", ACAOrigin);
	     socket_write(request,origins,(int)strlen(origins));
	    }
	  printf("3\n");

	    tmp = (char*)realloc(tmp,255);
	    if(strlen(uep->content_type)){
	      if(strlen(uep->content_type)>0){
	        sprintf(tmp,"Content-Type: %s\n", uep->content_type);
	      }else sprintf(tmp,"Content-Type: application/json\n");
	      socket_write(request, tmp, strlen(tmp));
	    }
	  printf("4\n");

	    if(strlen(uep->response)) {
	        tmp = realloc(tmp,128);
	        sprintf(tmp,"Content-Length: %d\n\n", (int)strlen(uep->response));
	        socket_write(request, tmp, strlen(tmp));
	        tmp = realloc(tmp,strlen(uep->response)+2);
 	        sprintf(tmp,"%s", uep->response);
	        socket_write(request, tmp, strlen(tmp));
	     }
 	  res=1;
	  break;
	}
	if(c_debug) printf("[end parse uep]\n");
	}

	free(origins);
  	free(tmp);

 return res;

}

int handle_virtual_files(http_request* request){

	int n = 0;
	int res=0;
	char virt[MAX_FILE_PATH];

	if(c_debug) printf("[start virtual files]\n");
 	while(1){
	  if(serv_conf.v_files[n]!=NULL){
	    sprintf(virt,"%s%s",&request->path[0],&request->file[0]);
	    if(strcmp(virt,serv_conf.v_files[n]->name)==0){
	      sprintf(request->path,"%s",serv_conf.v_files[n]->path);
	      sprintf(request->file,"%s",serv_conf.v_files[n]->file);
	      printf("virt: %s%s", request->path, request->file);
	      res=1;
	      break;
	    }
	  }else break;
	 n++;
	}

	if(c_debug) printf("[end virtual files: %d]\n",res);

 return res;
}

int parse_http(char* buffer, http_request* request){

        char* ptr;
	#ifndef _WIN32
	int res = 0;
#endif

	if(c_debug) printf("[parse_http]\n");

	ptr=strtok(&buffer[0]," ");
	if(ptr==NULL || strlen(ptr) >= sizeof(request->method)) return -1;
	strcpy(&request->method[0],ptr);

    char *target = strtok(NULL, " ");
    if (!target) return -1;

    /* Capture the protocol before validating the path so even rejected
       request targets receive the correct response version and HEAD behavior. */
    ptr = strtok(NULL, " ");
    if (!ptr || strlen(ptr) >= sizeof(request->httpv)) return -1;
    strcpy(request->httpv, ptr);
#ifdef _WIN32
    if (strtok(NULL, " ") != NULL) return -1;
#endif
    ptr = target;
    size_t target_len = strcspn(ptr, "?");
    if (!target_len || target_len >= sizeof(request->auth_target)) return -1;
    memcpy(request->auth_target, ptr, target_len);
    request->auth_target[target_len] = 0;
#ifdef _WIN32
    if (corny_win_parse_target(ptr, request) != 0) return -1;
#else
	if (!corny_auth_path_valid(request->auth_target)) return -1;
    const char *last_slash = strrchr(request->auth_target, '/');
    if (!last_slash || strlen(last_slash+1) >= sizeof(request->file)) return -1;
    size_t path_len = (size_t)(last_slash - request->auth_target) + 1;
    memcpy(request->path, request->auth_target, path_len);
    request->path[path_len] = 0;
    strcpy(request->file, last_slash+1);
    const char *query = strchr(ptr, '?');
    if (query) {
        if (strlen(query+1) >= sizeof(request->query_string)) return -1;
        strcpy(request->query_string, query+1);
    }
#endif

#ifdef _WIN32
    return 0;
#else

	if(strcmp(&request->path[0], CGI_BIN)==0){
	  strcpy(&request->path[0], &serv_conf.cgi_bin[0]);
	}

	if(handle_virtual_files(request) && c_debug) printf("Virtual file is active\n");

	if(strlen(&request->file[0])==0) {
	    return 1;
	}

	if(c_debug) printf("[exit parse_http]\n");

 return res;
#endif
}

void dump_request(http_request* r){

	int n = 0;
	printf("%s\n", r->request);
	while(1){
	 if(r->headers[n]==NULL) break;
	 if (!strncasecmp(r->headers[n], "Authorization=", 14) ||
         !strncasecmp(r->headers[n], "Proxy-Authorization=", 20))
         printf("[credential header redacted]\n");
     else printf("%s\n", r->headers[n]);
     ++n;
	}
}

char* get_header(const http_request *request, const char* header){
    size_t len = strlen(header);
    for (int n = 0; n < MAX_HTTP_HEADERS && request->headers[n]; n++) {
        if (!strncasecmp(request->headers[n], header, len)) {
            char *value = strchr(request->headers[n], '=');
            if (value) return value + 1;
        }
    }
    return NULL;
}

void parse_headers(char* buffer, http_request* request){
    char *colon = strchr(buffer, ':');
    if (!colon || colon == buffer || request->headers_len >= MAX_HTTP_HEADERS - 1)
        return;
    size_t name_len = (size_t)(colon - buffer);
    for (size_t i = 0; i < name_len; i++)
        if (!cgi_token_char((unsigned char)buffer[i])) return;
    const char *value = colon + 1;
    while (*value == ' ' || *value == '\t') value++;
    size_t len = strlen(value);
    while (len && (value[len-1] == ' ' || value[len-1] == '\t')) len--;
    char *entry = malloc(name_len + len + 2);
    if (!entry) return;
    memcpy(entry, buffer, name_len);
    entry[name_len] = '=';
    memcpy(entry + name_len + 1, value, len);
    entry[name_len + 1 + len] = '\0';
    request->headers[request->headers_len++] = entry;
    request->headers[request->headers_len] = NULL;
}

#ifndef _WIN32
void parse_env(http_response* res){

	int n = 0;
	char tmp[4096+1024];
	char cpy[4096+1024];

    /* Reserve 15 standard entries, 2 auth entries and the NULL terminator. */
    for (int h = 0; h < res->request->headers_len && n < MAX_ENV_VARS - 18; h++) {
        const char* header = res->request->headers[h];
        if (!header) break;
        if (strncasecmp(header, "Authorization=", 14) == 0 ||
            strncasecmp(header, "Proxy-Authorization=", 20) == 0) continue;
        memset(cpy, 0, sizeof(cpy));
        snprintf(tmp, sizeof(tmp), "%s", header);
        res->envp[n] = malloc(strlen(tmp) + 6);
        sprintf(res->envp[n], "HTTP_%s", toupperc(cpy, tmp, '='));
        n++;
    }

    if (!strcmp(res->request->method, HTTP_POST) ||
        !strcmp(res->request->method, HTTP_PUT)) {
        const char *type = get_header(res->request, "Content-Type=");
        snprintf(tmp, sizeof(tmp), "CONTENT_LENGTH=%d", res->request->post_data_len);
        res->envp[n++] = strdup(tmp);
        if (type) {
            snprintf(tmp, sizeof(tmp), "CONTENT_TYPE=%s", type);
            res->envp[n++] = strdup(tmp);
        }
    }

	sprintf(tmp,"QUERY_STRING=%s",&res->request->query_string[0]);
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

	sprintf(tmp,"REQUEST_METHOD=%s",&res->request->method[0]);
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

	sprintf(tmp,"REQUEST_URI=%s%s\?%s",&res->request->path[0],&res->request->file[0],&res->request->query_string[0]);
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

	strcpy(tmp,"REDIRECT_STATUS=200");
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

	sprintf(tmp,"SCRIPT_FILENAME=%s%s%s", &res->request->virtual_path[0], &res->request->path[0],&res->request->file[0]);
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

	sprintf(tmp,"SCRIPT_NAME=%s", &res->request->file[0]);
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

	sprintf(tmp,"SERVER_NAME=%s", &serv_conf.server_name[0]);
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

	if(res->request->cSSL!=NULL){
	  sprintf(tmp,"HTTPS=true");
	  res->envp[n] = (char*)malloc(strlen(tmp)+1);
	  strcpy(res->envp[n], tmp);
	  n++;
	}

	ip_to_domain(res->request->clientIP, res->request->clientDomain);
	sprintf(tmp,"REMOTE_HOST=%s", res->request->clientDomain);
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

	sprintf(tmp,"REMOTE_ADDR=%s", res->request->clientIP);
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

	sprintf(tmp,"HTTP_REFERER=%s", get_header(res->request,"Referer=")!=NULL?get_header(res->request,"Referer="):"");
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

	sprintf(tmp,"SERVER_PORT=%d", serv_conf.port);
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

	sprintf(tmp,"SERVER_SOFTWARE=%s %s", ORG_SERVER_NAME, ORG_SERVER_VERSION);
	res->envp[n] = (char*)malloc(strlen(tmp)+1);
	strcpy(res->envp[n], tmp);
	n++;

    res->envp[n] = NULL;
}

#endif

int read_post_data(http_request *request, unsigned int len){
    if (len > serv_conf.max_post_data || len > INT_MAX) return -1;
    request->post_data_len = 0;
    if (!len) return 0;
    request->post_data = malloc(len);
    if (!request->post_data) return -1;
    while ((unsigned int)request->post_data_len < len) {
        int r = socket_read(request,
            (char *)request->post_data + request->post_data_len,
            (int)(len - (unsigned int)request->post_data_len));
        if (r < 0 && errno == EINTR && request->cSSL == NULL) continue;
        if (r <= 0) return -1;
        request->post_data_len += r;
    }
    return request->post_data_len;
}

virtual_host* get_virtual_host(char* host) {
    if (!host) return NULL;
    size_t len = strcspn(host, ":");
    for (size_t i = 0; i < MAX_VIRTUAL_HOSTS && serv_conf.v_hosts[i]; ++i) {
        virtual_host *candidate = serv_conf.v_hosts[i];
        if (strlen(candidate->name) == len && !strncasecmp(candidate->name, host, len))
            return candidate;
    }
    return NULL;
}


static int exec_request_limited(corny_socket sockfd, char* clientIP, void* cSSL, int last);

void handle_request(corny_socket sockfd, char* clientIP, void* cSSL){
    int max = serv_conf.max_keep_alive_requests;
    if (max < 1) max = 1;

    /* Timeouts are configured in microseconds, on both HTTP and TLS sockets. */
    long timeout = serv_conf.keep_alive_timeout;
    if (timeout <= 0) timeout = 500000;
#ifdef _WIN32
    if (corny_win_timeout(sockfd, timeout) < 0) return;
#else
    struct timeval tv = { .tv_sec = timeout / 1000000,
                          .tv_usec = timeout % 1000000 };
    if (setsockopt(sockfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0)
        return;
#endif

    if (c_debug) printf("[handle_request]\n");
    for (int i = 0; i < max; i++) {
        if (exec_request_limited(sockfd, clientIP, cSSL, i == max - 1)
                != CONN_KEEP_ALIVE) break;
    }
    if (c_debug) printf("[exit handle_request]\n");
}

int exec_request(corny_socket sockfd, char* clientIP, void* cSSL){
    return exec_request_limited(sockfd, clientIP, cSSL, 0);
}

#ifndef _WIN32
/* The auth preview refuses filesystem aliases when realms exist. The document
   root and CGI location are trusted administrator configuration. Linux
   still uses its legacy path-based IO; the site must not be writable by
   untrusted local users. */
static int linux_auth_file(http_request *request) {
    if (!serv_conf.auth[0]) return 1;
    char root[MAX_FILE_PATH], actual[MAX_FILE_PATH], expected[MAX_FILE_PATH];
    char candidate[MAX_FILE_PATH], logical[MAX_FILE_PATH];
    if (!realpath(request->virtual_path, root)) return 0;
    const char *path = request->path;
    int cgi = !strncmp(request->auth_target, CGI_BIN, strlen(CGI_BIN));
    if (cgi) {
        if (strcmp(path, serv_conf.cgi_bin)) return 0;
        int n = snprintf(candidate, sizeof(candidate), "%s%s", root, path);
        if (n < 0 || (size_t)n >= sizeof(candidate) || !realpath(candidate, root)) return 0;
        path = "/";
    }
    int n = snprintf(logical, sizeof(logical), "%s%s", cgi ? CGI_BIN : path, request->file);
    if (n < 0 || (size_t)n >= sizeof(logical) ||
        !corny_auth_canonical(request, &serv_conf, logical)) return 0;
    n = snprintf(expected, sizeof(expected), "%s%s%s", root, path, request->file);
    if (n < 0 || (size_t)n >= sizeof(expected)) return 0;
    size_t len = strlen(expected);
    while (len > 1 && expected[len-1] == '/') expected[--len] = 0;
    if (!realpath(expected, actual)) {
        /* Missing files are harmless; for PUT, validate the parent. */
        if (errno != ENOENT && errno != ENOTDIR) return 0;
        if (strcmp(request->method, HTTP_PUT)) return 1;
        char *slash = strrchr(expected, '/');
        if (!slash || slash == expected) return 0;
        *slash = 0;
        return realpath(expected, actual) && !strcmp(expected, actual);
    }
    if (strcmp(expected, actual)) return 0;
    struct stat st;
    return stat(actual, &st) == 0 &&
           (S_ISDIR(st.st_mode) || (S_ISREG(st.st_mode) && st.st_nlink == 1));
}
#endif

static int exec_request_limited(corny_socket sockfd, char* clientIP, void* cSSL, int last){


	int r=0;
	char buffer[2048];
	char tmp[4096];
	#ifndef _WIN32
	char* host;
#endif
	int ret = CONN_CLOSE;

	http_request request;
	memset(&request,0,sizeof(http_request));

	request.sockfd = sockfd;
	request.cSSL = cSSL;
    strcpy(request.connection, "close");
    snprintf(request.clientIP, sizeof(request.clientIP), "%s", clientIP);

	memset(buffer,0,2048);

	r=readline(&request, buffer, 2048);
	if(r<1) return CONN_CLOSE;

	strcpy(request.request,buffer);

	if(c_debug) printf("[readline]\n");

	sprintf(log_tmp,"%s|%s|%d|%s\n", buffer, clientIP, serv_conf.port, clip(get_date_time(tmp)));
	logc(ACCESS, "%s", log_tmp);

	strcpy(&request.virtual_path[0],&serv_conf.www_root[0]);
	memset(tmp,0,4048);

    int parse_h = parse_http(buffer, &request);

    /* Consume the bounded header section even if the request target was
       rejected. Closing a Winsock TCP socket with unread request headers
       can reset the connection before the client receives the 400 body.
       Invalid targets still never reach authentication or routing. */

	while((r=readline(&request,buffer,1024))>0){
	 if(request.headers_len>=MAX_HTTP_HEADERS) {
		fprintf(stderr,"Header count greater than %d\n", MAX_HTTP_HEADERS);
        free_request(&request);
        return CONN_CLOSE;
     }
     int previous = request.headers_len;
     parse_headers(buffer,&request);
     if (request.headers_len != previous + 1) {
         free_request(&request);
         return CONN_CLOSE;
     }
    }
    if (r < 0) {
        free_request(&request);
        return CONN_CLOSE;
    }
    if (parse_h < 0 || (strcmp(request.httpv, "HTTP/1.1") &&
                        strcmp(request.httpv, "HTTP/1.0"))) {
        cgi_error(&request, "400 Bad Request");
        free_request(&request);
        return CONN_CLOSE;
    }
    if(dump_req) dump_request(&request);
#ifdef _WIN32
    int win_upload = corny_win_upload_route(&request);
    if (win_upload && !corny_win_upload_gate(&request, &serv_conf)) {
        corny_win_status_response(&request, "403 Forbidden", 0);
        free_request(&request); return CONN_CLOSE;
    }
#endif
    if (corny_auth_request(&request, &serv_conf, request.auth_target)) {
        free_request(&request); return CONN_CLOSE;
    }


	if(c_debug) printf("[exit read_headers]\n");


#ifndef _WIN32
    /* Authorize URL and configured virtual-file destination independently.
       CGI mapping is a trusted configured filesystem location, not a URL. */
    char mapped[MAX_FILE_PATH];
    int mapped_n = snprintf(mapped, sizeof(mapped), "%s%s", request.path, request.file);
    if (mapped_n < 0 || (size_t)mapped_n >= sizeof(mapped) ||
        (strncmp(request.auth_target, CGI_BIN, strlen(CGI_BIN)) &&
         !corny_auth_path_valid(mapped))) {
        cgi_error(&request, "403 Forbidden"); free_request(&request); return CONN_CLOSE;
    }
    if (strncmp(request.auth_target, CGI_BIN, strlen(CGI_BIN)) &&
        corny_auth_request(&request, &serv_conf, mapped)) {
        free_request(&request); return CONN_CLOSE;
    }
    /* Endpoints and proxy responses remain close-only. */
    if (handle_user_enpoints(&request) == 1) {
        free_request(&request);
        return CONN_CLOSE;
    }

	// Set virtual path if Host header matches.
	if((host=get_header(&request,"Host="))!=NULL){
	  virtual_host* h = get_virtual_host(host);
	  if(h!=NULL){
	   // Setting virtual_path.
	   strcpy(&request.virtual_path[0], &h->path[0]);
	  }else{
	   // No virtual path defaulting to www_root.
	   strcpy(&request.virtual_path[0], &serv_conf.www_root[0]);
	  }
	}

	if(!is_regular_file(&serv_conf, &request) && strcmp(request.method,HTTP_PUT)!=0 && strcmp(request.method,HTTP_DELETE)!=0){
	  snprintf(tmp, sizeof(tmp), "%s%s%s", request.path, request.file, request.file[0] ? "/" : "");
      if (strlen(tmp) >= sizeof(request.path)) { cgi_error(&request, "400 Bad Request"); free_request(&request); return CONN_CLOSE; }
	  request.file[0]='\0';
	  strcpy(request.path,tmp);
	  parse_h=-1;
	}


	// Handle proxy relay.
	if(serv_conf.v_proxys[0]!=NULL && !request.authenticated_realm){
	  if(handle_proxy(sockfd,&request)==0){
  	        free_request(&request);
		return CONN_CLOSE;
	  }
	  if(c_debug) printf("No proxy match continuing\n");
	}


	if(c_debug) printf("exit [read virtual_path]\n");

	if(parse_h != 0 && find_default_page(&request)==0){
      if (!linux_auth_file(&request)) {
          cgi_error(&request, "403 Forbidden"); free_request(&request); return CONN_CLOSE;
      }
	 if(c_debug) printf("[no default page]\n");
        /* A missing path is not a directory with listing disabled. */
        char directory[MAX_FILE_PATH];
        struct stat st;
        int n = snprintf(directory, sizeof(directory), "%s/%s%s%s",
                         serv_conf.workdir, request.virtual_path,
                         request.path, request.file);
        if (n < 0 || (size_t)n >= sizeof(directory)) {
            send_forbidden(&request);
        } else if (stat(directory, &st) < 0) {
            if (errno == ENOENT || errno == ENOTDIR)
                send_bad_request2(&request);
            else
                send_forbidden(&request);
        } else if (S_ISDIR(st.st_mode) &&
                   strcmp(serv_conf.allow_dir_listing, "yes") == 0) {
            send_list_dir(&request);
        } else {
            send_forbidden(&request);
        }
        free_request(&request);
        return CONN_CLOSE;
    }
    if(c_debug) printf("[exit default page]\n");
    if (!linux_auth_file(&request)) {
        cgi_error(&request, "403 Forbidden"); free_request(&request); return CONN_CLOSE;
    }

#endif

    /* HTTP/1.1 is persistent by default; HTTP/1.0 requires keep-alive.
     * Honor close across every Connection header, and the request limit. */
    int keep = !strcmp(request.httpv, "HTTP/1.1");
    int close_requested = 0;
    int length_headers = 0;
    const char *length = NULL;
    int unsupported_transfer = 0;
    for (int i = 0; i < request.headers_len; i++) {
        const char *h = request.headers[i];
        if (!strncasecmp(h, "Connection=", 11)) {
            if (cgi_named_token(h + 11, "close")) close_requested = 1;
            if (cgi_named_token(h + 11, "keep-alive")) keep = 1;
        } else if (!strncasecmp(h, "Content-Length=", 15)) {
            length = h + 15;
            length_headers++;
        } else if (!strncasecmp(h, "Transfer-Encoding=", 18)) {
            unsupported_transfer = 1;
        }
    }

    /* Cornelia does not decode chunked request bodies. Never reuse a
     * connection whose next request boundary cannot be established. */
    unsigned long body_len = 0;
    int invalid_body = unsupported_transfer || length_headers > 1;
    if (length && !invalid_body) {
        char *end;
        errno = 0;
        body_len = strtoul(length, &end, 10);
        invalid_body = *length < '0' || *length > '9' || *end ||
                       errno == ERANGE || body_len > INT_MAX;
#ifndef _WIN32
        invalid_body = invalid_body || body_len > serv_conf.max_post_data;
#endif
    }
    if (invalid_body) {
        cgi_error(&request, "400 Bad Request");
        free_request(&request);
        return CONN_CLOSE;
    }
#ifdef _WIN32
    /* The isolated store performs its own body/method checks and is close-only. */
    if (win_upload) {
        corny_win_upload_response(&request, &serv_conf, length_headers, body_len);
        free_request(&request);
        return CONN_CLOSE;
    }
    /* The only other route accepting a body is an explicitly mapped CGI POST.
       Never reuse a connection if we reject a body before consuming it. */
    int win_cgi = corny_win_cgi_route(&request, &serv_conf);
    int post = !strcmp(request.method, HTTP_POST);
    if ((!win_cgi || !post) && body_len) {
        int read_method = !strcmp(request.method, HTTP_GET) ||
                          !strcmp(request.method, HTTP_HEAD) ||
                          !strcmp(request.method, HTTP_OPTIONS);
        corny_win_status_response(&request, read_method ? "400 Bad Request" :
                                 "405 Method Not Allowed", win_cgi);
        free_request(&request);
        return CONN_CLOSE;
    }
    if (win_cgi && post && (body_len > CORNY_WIN_CGI_MAX_INPUT ||
                            body_len > serv_conf.max_post_data)) {
        corny_win_status_response(&request, "413 Payload Too Large", 1);
        free_request(&request);
        return CONN_CLOSE;
    }
    /* Reject ambiguous/unsupported expectations. A valid 100-continue is
       acknowledged only for a configured CGI POST with a bounded body. */
    const char *expect = NULL;
    int expect_count = 0;
    for (int i = 0; i < request.headers_len; ++i) {
        if (!strncasecmp(request.headers[i], "Expect=", 7)) {
            expect = request.headers[i] + 7;
            ++expect_count;
        }
    }
    if (expect_count) {
        if (expect_count != 1 || strcasecmp(expect, "100-continue") ||
            !win_cgi || !post || !body_len || strcmp(request.httpv, "HTTP/1.1")) {
            corny_win_status_response(&request, "417 Expectation Failed", win_cgi);
            free_request(&request);
            return CONN_CLOSE;
        }
        const char interim[] = "HTTP/1.1 100 Continue\r\n\r\n";
        if (socket_write(&request, interim, sizeof(interim)-1) != sizeof(interim)-1) {
            free_request(&request);
            return CONN_CLOSE;
        }
    }
#endif
    if (body_len && read_post_data(&request, (unsigned int)body_len) < 0) {
        free_request(&request);
        return CONN_CLOSE;
    }
    strcpy(request.connection, keep && !close_requested && !last ?
           "keep-alive" : "close");


	if(c_debug) printf("exit [content-length]\n");

#ifdef _WIN32
    if (win_cgi) corny_win_cgi_response(&request, &serv_conf);
    else corny_win_static_response(&request, &serv_conf);
#else
	exec_response(&request);
#endif
	if(c_debug) printf("exit [exec_response]\n");

	if(strcmp(&request.connection[0],"keep-alive")==0) ret = CONN_KEEP_ALIVE;

	(void)(r);
	free_request(&request);

 return ret;
}

/* RFC quality values are 0..1 with at most three decimal digits. */
static int encoding_quality(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (p == end) return 1000;
    if (*p++ != ';') return 0;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (p == end || (*p != 'q' && *p != 'Q')) return 0;
    p++;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (p == end || *p++ != '=') return 0;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (p == end || (*p != '0' && *p != '1')) return 0;
    int q = (*p++ - '0') * 1000;
    if (p < end && *p == '.') {
        p++;
        int place = 100;
        while (p < end && *p >= '0' && *p <= '9') {
            if (!place || (q >= 1000 && *p != '0')) return 0;
            q += (*p++ - '0') * place;
            place /= 10;
        }
    }
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    return p == end && q <= 1000 ? q : 0;
}

int accept_encoding(const http_request *request, const char *enc) {
    int explicit_q = -1, wildcard_q = -1;
    size_t enc_len = strlen(enc);
    for (int i = 0; i < MAX_HTTP_HEADERS && request->headers[i]; i++) {
        const char *p = request->headers[i];
        if (strncasecmp(p, "Accept-Encoding=", 16)) continue;
        p += 16;
        while (*p) {
            while (*p == ' ' || *p == '\t' || *p == ',') p++;
            const char *start = p;
            while (*p && *p != ',' && *p != ';' && *p != ' ' && *p != '\t') p++;
            size_t len = (size_t)(p - start);
            const char *end = p;
            while (*end && *end != ',') end++;
            int q = encoding_quality(p, end);
            if (len == enc_len && !strncasecmp(start, enc, len))
                explicit_q = explicit_q < 0 || q < explicit_q ? q : explicit_q;
            if (len == 1 && *start == '*')
                wildcard_q = wildcard_q < 0 || q < wildcard_q ? q : wildcard_q;
            p = end;
        }
    }
    return (explicit_q >= 0 ? explicit_q : wildcard_q) > 0;
}

int is_regular_file(const server_conf* serv, const http_request* request) {

    char path[MAX_FILE_PATH];

    int n = snprintf(path, sizeof(path), "%s/%s%s%s",
                     serv->workdir, request->virtual_path, request->path, request->file);
    if (n < 0 || (size_t)n >= sizeof(path)) return 0;
    struct stat path_stat;
    return stat(path, &path_stat) == 0 && S_ISREG(path_stat.st_mode);
}

void free_request(http_request* r){

	int n = 0;
	while(1){
	 if(r->headers[n]==NULL) break;
	 if (!strncasecmp(r->headers[n], "Authorization=", 14) || !strncasecmp(r->headers[n], "Proxy-Authorization=", 20)) corny_secret_clear(r->headers[n], strlen(r->headers[n]));
     free(r->headers[n++]);
	}
	if(r->post_data!=NULL) free(r->post_data);
}

void free_response(http_response* r){

	int n = 0;
	while(1){
	 if(r->envp[n]==NULL) break;
	 free(r->envp[n++]);
	}
}

int read_http_responses(){

  	int len;
  	int r;
  	FILE* fd;
	char file[1024];
	char buffer[1024];

	sprintf(file,"%s/conf/404.txt", getenv("CORNELIA_HOME"));
  	if((fd=fopen(file,"r"))!=NULL){
   	  fseek(fd,0L,SEEK_END);
   	  len = ftell(fd);
   	  fseek(fd,0L,SEEK_SET);
   	  bad_request = (char*)calloc((size_t)len + 1, 1);
   	  r=fread(bad_request,1,len,fd);
   	  (void)(r);
   	  fclose(fd);
  	}else {
	  printf("Bad file: missing conf/404.txt\n");
	  fprintf(stderr,"Bad file: missing conf/404.txt\n");
	  return -1;
	}

	sprintf(file,"%s/conf/500.txt", getenv("CORNELIA_HOME"));
        if((fd=fopen(file,"r"))!=NULL){
          fseek(fd,0L,SEEK_END);
          len = ftell(fd);
          fseek(fd,0L,SEEK_SET);
          internal_server_error = (char*)calloc((size_t)len + 1, 1);
          r=fread(internal_server_error,1,len,fd);
          (void)(r);
          fclose(fd);
        }else{
	  fprintf(stderr,"Bad file: missing conf/500.txt\n");
	  printf("Bad file: missing conf/500.txt\n");
	  return -1;
	}

       sprintf(file,"%s/conf/403.txt", getenv("CORNELIA_HOME"));
       if((fd=fopen(file,"r"))!=NULL){
          fseek(fd,0L,SEEK_END);
          len = ftell(fd);
          fseek(fd,0L,SEEK_SET);
          forbidden = (char*)calloc((size_t)len + 1, 1);
          r=fread(forbidden,1,len,fd);
          (void)(r);
          fclose(fd);
        }else{
          fprintf(stderr,"Bad file: missing conf/403.txt\n");
          printf("Bad file: missing conf/403.txt\n");
          return -1;
        }

       sprintf(file,"%s/conf/401.txt", getenv("CORNELIA_HOME"));
       if((fd=fopen(file,"r"))!=NULL){
          fseek(fd,0L,SEEK_END);
          len = ftell(fd);
          fseek(fd,0L,SEEK_SET);
          unauthorized = (char*)calloc((size_t)len + 1, 1);
          r=fread(unauthorized,1,len,fd);
          (void)(r);
          fclose(fd);
        }else{
          fprintf(stderr,"Bad file: missing conf/401.txt\n");
          printf("Bad file: missing conf/401.txt\n");
          return -1;
        }


       sprintf(file,"%s/conf/Access-Control-Allow.txt", getenv("CORNELIA_HOME"));
        ACAOrigin = (char*)malloc(4096);
	memset(ACAOrigin,0,4096);
       if((fd=fopen(file,"r"))!=NULL){
	 while((fgets(buffer,1024,fd))!=NULL){
	   if(strstr(buffer,"#")!=NULL) continue;
	   strcat(ACAOrigin,buffer);
	 }
	 clipend(ACAOrigin);
	 if(ACAOrigin[strlen(ACAOrigin)-1]!='\n') strcat(ACAOrigin,"\n");
  	 fclose(fd);
        }else{
          fprintf(stderr,"Bad file: missing conf/Access-Control-Allow\n");
          printf("Bad file: missing conf/Access-Control-Allow-Origin\n");
          return -1;
        }


 return 0;
}

char* encode_url(unsigned char* url, char* url_enc){

	char rfc3986[256] = {0};
	char html5[256] = {0};

	url_encoder_rfc_tables_init(&html5[0], &rfc3986[0], 256);
	url_encode( &html5[0], url, url_enc);

 return url_enc;
}

#ifndef _WIN32
int setenv(const char *name, const char *value, int overwrite);

void check_conf(int use_ssl, int use_tls){


	if(serv_conf.port==0){
	  printf("Warning: http port missing - defaulting to 8080\n");
	  serv_conf.port=8080;
	}
	if(use_ssl && serv_conf.ssl_port==0){
	  printf("Warning: ssl port missing - defaulting to 8081\n");
	  serv_conf.ssl_port=8081;
	}
	if(use_tls && serv_conf.tls_port==0){
	  printf("Warning: tls port missing - defaulting to 8082\n");
	  serv_conf.tls_port=8081;
	}
	if(strlen(&serv_conf.www_root[0])==0){
	  printf("Warning: www root missing - defaulting to 'www'\n");
	  strcpy(&serv_conf.www_root[0],"www");
	}
	if(serv_conf.keep_alive_timeout==0){
	  printf("Warning: keep-alive timeout missing - defaulting to 500000\n");
          serv_conf.keep_alive_timeout=500000;
	}

}

void set_user_proxy(char* cmd){

	char* ptr = strtok(cmd,"=");
	if(ptr!=NULL){
	  user_proxy_target = (proxy_target*)malloc(sizeof(proxy_target));
	  strcpy(user_proxy_target->host,ptr);
	  ptr=strtok(NULL,":");
	  if(ptr!=NULL){
	    strcpy(user_proxy_target->proxy_host,ptr);
	    user_proxy_target->proxy_port=atoi(strtok(NULL,":"));
	  }
	  if((ptr=strtok(NULL,":"))!=NULL){
	    sprintf(user_proxy_target->type,"%s", ptr);
	  }
	  else {
	    sprintf(user_proxy_target->type,"%s","http");
	  }
	}

}

void usage(){

	printf("\nCornelia Web Server (c) CrazedoutSoft 2022\n\n");
	printf("usage: cornelia_d [OPTIONW]\n");
	printf("example: cornelia -tls -c myconf.conf -p 8080\n\n");
	printf("-http\tHTTP (Default)\n");
	printf("-ssl\tHTTP/SSL\n");
	printf("-tls\tHTTP/TLS\n");
	printf("-c\t<conf_file>\n");
	printf("-p\t<server_port>\n");
	printf("-ssl\t<server_ssl_port>\n");
	printf("-tsl\t<server_tsl_port>\n");
	printf("-i \tprints config\n");
	printf("-d \tdebug mode\n");
	printf("-reload\t Reload conf on change\n");
	printf("-head \tprint request headers to stdout\n");
	printf("-proxy\tset up proxy target [-proxy:<local_host>=<remote_host>:<port>:<type> (http or ssl)]\n");
	printf("-uep\tset up endpoint [-uep:/myendpoint%%{\\\"name\\\":\\\"value\\\"}%%application/json\n");
	printf("                        [-uep:/myendpoint%%file:myjson.js%%application/json\n");
	printf("                        Content-Type defaults to 'application/json' if omitted.\n");
	printf("--help prints this message\n\n");

}


int main(int args, char* argv[]){

	int  user_port = 0;
	int  user_ssl_port=0;
	int  user_tsl_port=0;
	int  dump_c=0;
	char *ptr;
	char dir[1024];
	int use_ssl=0;
	int use_tls=0;
	user_endpoint* uep = NULL;

	get_work_dir(dir,1024);

	memset(local_proto,0,sizeof(local_proto));

	if(getenv("CORNELIA_HOME")==NULL){
	  printf("env CORNELIA_HOME should be set to cornelia_d workdir\n");
	  printf("export CORNELIA_HOME=<dir of cornelia_d>\n");
	  printf("Asuming: %s - Lets's try it..\n", dir);
	  setenv("CORNELIA_HOME",dir,1);
	}

	if(args>1){

	 for(int i = 0; i < args; i++){
	  if(strcmp(argv[i],"-c")==0) {
		if(i+1>=args){
		  printf("Bad conf file:<null>\nTry --help\n");
		  return -1;
		}
		strcpy(&conf_file[0], argv[i+1]);
	  }
	  else if(strcmp(argv[i],"-p")==0 && i<args-1 && i+1<args) {
		user_port=atoi((ptr=argv[i+1]));
		if(user_port==0) {
		 printf("Bad port:%s\nTry --help\n", ptr);
		 return -1;
		}
	  }
	  else if(strcmp(argv[i],"-ssl_p")==0 && i<args-1 && i+1<args) {
                user_ssl_port=atoi((ptr=argv[i+1]));
                if(user_ssl_port==0) {
                 printf("Bad ssl port:%s\nTry --help\n", ptr);
                 return -1;
                }
          }
	  else if(strcmp(argv[i],"-tsl_p")==0 && i<args-1 && i+1<args) {
                user_tsl_port=atoi((ptr=argv[i+1]));
                if(user_tsl_port==0) {
                 printf("Bad ssl port:%s\nTry --help\n", ptr);
                 return -1;
                }
          }
	  else if(strcmp(argv[i],"-reload")==0) auto_reload_conf=1;
	  else if(strcmp(argv[i],"-head")==0) dump_req=1;
	  else if(strcmp(argv[i],"-ssl (Deprecated)")==0) use_ssl=1;
	  else if(strcmp(argv[i],"-tls")==0) use_tls=1;
	  else if(strcmp(argv[i],"-i")==0) dump_c=1;
	  else if(strcmp(argv[i],"-d")==0) c_debug=1;
	  else if(strstr(argv[i],"-uep")!=NULL){
	    uep = get_user_endpoint(strstr(argv[i],"-uep"));
	  }
	  else if(strstr(argv[i],"-proxy")!=NULL){
	    set_user_proxy(&argv[i][7]);
	  }
	  else if(strstr(argv[i],"-help")!=NULL) {
		usage();
		return 0;
	  }
	 }
	}

	check_shutdown(0);
	if(read_http_responses()==-1) return -1;

	memset(&serv_conf,0,sizeof(server_conf));
	memset(&a_conf,0,sizeof(auth_conf));
	if(c_debug) printf("\nDebug mode is on\n");

	int config_ok = init_conf(&conf_file[0], &serv_conf) == 0;
    if(config_ok){

	  if(uep!=NULL) add_user_endpoint(uep,&serv_conf);

	  // Add User proxy target if exists.
	  if(user_proxy_target!=NULL){
	    int n=0;
	    while(serv_conf.v_proxys[n]!=NULL){
	      n++;
	    }
	    serv_conf.v_proxys[n] = (proxy_target*)malloc(sizeof(proxy_target));
	    memcpy(serv_conf.v_proxys[n],user_proxy_target,sizeof(proxy_target));
	    serv_conf.v_proxys[n+1]=NULL;
	  }


  	  if(user_port>0) serv_conf.port=user_port;
  	  if(user_ssl_port>0) serv_conf.ssl_port=user_ssl_port;
  	  if(user_tsl_port>0) serv_conf.tls_port=user_tsl_port;
	  if(dump_c) {print_server_conf(&serv_conf);}
	  else {
	   check_conf(use_ssl, use_tls);
	   if(use_ssl==0 && use_tls==0){
		strcpy(local_proto, HTTP_PROTO);
		init_server();
	   }else if(use_ssl){
		#ifndef NO_SSL
		strcpy(local_proto, SSL_PROTO);
		init_ssl_server(&serv_conf);
		#endif
		#ifdef NO_SSL
		printf("This Cornelia Web Server was compiled without SSL.(make no_ssl)\n");
		#endif
	   }else if(use_tls){
		#ifndef NO_SSL
		strcpy(local_proto, TLS_PROTO);
		init_tls_server(&serv_conf);
		#endif
		#ifdef NO_SSL
		printf("This Cornelia Web Server was compiled without TLS. (make no_ssl)\n");
		#endif
	   }
          }
	}

	if(user_proxy_target!=NULL) free(user_proxy_target);
	free(bad_request);
	free(internal_server_error);
	free(forbidden);
	free(unauthorized);
    free_conf(&serv_conf);
 return config_ok ? 0 : 1;
}


#else
int main(int argc, char **argv) {
    return corny_windows_main(argc, argv);
}
#endif
