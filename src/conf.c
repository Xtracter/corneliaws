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

#include "../include/webs.h"
#include "../include/http_auth.h"
#include "../include/password.h"
#ifdef _WIN32
#include "../include/platform_win.h"
#endif
#include "../include/misc.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define SERVER_CONF 		"[server_conf]"
#define AUTH_CONF   		"[auth_conf]"
#define CONTENT_TYPE_CONF   	"[content_type_conf]"
#define CGI_BIN_CONF		"[cgi_exec_conf]"
#define VHOSTS_CONF		"[virtual_hosts]"
#define VHOSTS_FILES		"[virtual_files]"
#define VPROXYS_CONF		"[proxy_targets]"
#define UEP_CONF		"[user_endpoints]"

void print_server_conf(server_conf* serv){

	int n = 0;

	printf("[server_conf]\n");
	printf("server.name=%s\n", &serv->server_name[0]);
	printf("server.bind.address=%s\n", serv->bind_address);
	printf("server.port=%d\n", serv->port);
	printf("server.ssl.port=%d\n", serv->ssl_port);
	printf("server.tls.port=%d\n", serv->tls_port);
	printf("server.ssl.certpm=%s\n", &serv->cert[0]);
	printf("server.ssl.keypm=%s\n", &serv->cert_key[0]);
	printf("server.tls.certcrt=%s\n", &serv->certcrt[0]);
	printf("server.tls.keycrt=%s\n", &serv->keycrt[0]);
	printf("server.logfile=%s\n", &serv->logfile[0]);
	printf("server.www_root=%s\n", &serv->www_root[0]);
	printf("server.default_page=%s\n", &serv->default_page[0]);
	printf("#cgi-bin value must be relative too www_root and start with /\n");
	printf("#bug in this release do not change cgi-bin value.\n");
	printf("server.cgi-bin=%s\n", &serv->cgi_bin[0]);
	printf("server.allow_dir_listning=%s\n", &serv->allow_dir_listing[0]);
	printf("server.max.keep_alive.requests=%d\n", serv->max_keep_alive_requests);
	printf("#microseconds 1 sec=1000000\n");
	printf("#this value should be as short as possible as long it works. try 250000\n");
	printf("server.keep_alive.timeout=%d\n", serv->keep_alive_timeout);
	printf("server.max_post_data=%d\n", serv->max_post_data);
	printf("server.allow.http.put=%s\n", serv->allow_put);
	printf("server.allow.http.delete=%s\n", serv->allow_delete);
	printf("server.http.rest.path=%s\n", serv->rest_path);
	printf("[server_conf]\n\n");


	printf("[content_type_conf]\n");
        n=0;
        while(1){
         if(serv->content_types[n]==NULL) break;
           printf("%s=%s\n", &serv->content_types[n]->file_ext[0],
                &serv->content_types[n]->content_type[0]);
           n++;
        }
	printf("[content_type_conf]\n\n");
	printf("[cgi_exec_conf]\n");

        n=0;
        while(1){
          if(serv->exec_c[n]==NULL) break;
          printf("%s=%s\n", &serv->exec_c[n]->ext[0], &serv->exec_c[n]->exec[0]);
          n++;
        }
	printf("[cgi_exec_conf]\n\n");

	printf("[auth_conf]\n");

	n=0;
	char realms[MAX_AUTH_REALMS * 128];
	memset(realms,0,sizeof(realms));
	while(1){
	  if(serv->auth[n]==NULL) break;
	  strcat(&realms[0],&serv->auth[n]->realm[0]);
	  strcat(&realms[0],",");
	  n++;
	}
	if (realms[0]) realms[strlen(&realms[0])-1]='\0';
	printf("auth.realms=%s\n", &realms[0]);

	n=0;
	while(1){
	  if(serv->auth[n]==NULL) break;
	  printf("auth.%s.path=%s\n", &serv->auth[n]->realm[0], &serv->auth[n]->path[0]);
	  printf("auth.%s.users=%s\n", &serv->auth[n]->realm[0], &serv->auth[n]->password_file[0]);
	  n++;
	}


	printf("[auth_conf]\n\n");


	printf("[virtual_hosts]\n");
        n=0;
        while(1){
          if(serv->v_hosts[n]==NULL) break;
          printf("%s/%s\n", &serv->v_hosts[n]->name[0], &serv->v_hosts[n]->path[0]);
          n++;
        }
	printf("[virtual_hosts]\n\n");

        printf("[virtual_files]\n");
        n=0;
        while(1){
          if(serv->v_files[n]==NULL) break;
          printf("%s %s %s\n", &serv->v_files[n]->name[0], &serv->v_files[n]->path[0],&serv->v_files[n]->file[0]);
          n++;
        }
        printf("[virtual_files]\n\n");

	printf("[proxy_targets]\n");
	n=0;
	while(1){
		if(serv->v_proxys[n]==NULL) break;
		printf("%s=%s:%d\n", serv->v_proxys[n]->host, serv->v_proxys[n]->proxy_host, serv->v_proxys[n]->proxy_port);
		n++;
	}
	printf("[proxy_targets]\n\n");

	printf("[user_enpoints]\n");
	n = 0;
	while(1){
	 if(serv->uep[n]==NULL) break;
	 printf("%s%c%s%c%s\n", serv->uep[n]->endpoint, '%', serv->uep[n]->response, '%', serv->uep[n]->content_type);
	 n++;
	}
	printf("[user_enpoints]\n\n");

}


/* Validate canonical dotted-decimal IPv4 without depending on Winsock startup.
 * Reject shorthand, hostnames, IPv6, whitespace and ambiguous leading zeros. */
static int valid_bind_ipv4(const char *p) {
    for (int octet = 0; octet < 4; ++octet) {
        unsigned int value = 0, digits = 0;
        if (*p == '0' && p[1] >= '0' && p[1] <= '9') return 0;
        while (*p >= '0' && *p <= '9') {
            if (++digits > 3) return 0;
            value = value * 10 + (unsigned int)(*p++ - '0');
        }
        if (!digits || value > 255) return 0;
        if (octet < 3) {
            if (*p++ != '.') return 0;
        } else if (*p != '\0') return 0;
    }
    return 1;
}

static int read_server_conf(FILE* fd, server_conf* serv){

    char* buffer = (char*)malloc(1024);
    char* chome = (char*)malloc(1024);
    char* ptr;

    strcpy(chome, getenv("CORNELIA_HOME"));

    while((fgets(buffer,1024,fd))!=NULL){

	if(buffer[0]=='#') continue;
	if(strcmp(clip(buffer),SERVER_CONF)==0) break;

        /* Unlike older settings, do not silently ignore malformed/duplicate
         * bind directives: an invalid recognized directive must not widen exposure. */
        const char *line = buffer + strspn(buffer, " \t");
        if (!strncmp(line, "server.bind.address", 19)) {
            const char *value = line + 19;
            if (line != buffer || *value != '=' || serv->bind_address[0] ||
                !valid_bind_ipv4(value + 1)) {
                fprintf(stderr, "Invalid or duplicate server.bind.address (expected numeric IPv4).\n");
                free(chome);
                free(buffer);
                return -1;
            }
            strcpy(serv->bind_address, value + 1);
            continue;
        }
	if((ptr=strstr(buffer,"server.www_root="))!=NULL){
	 strcpy(&serv->www_root[0], ptr+16);
	}
	else if((ptr=strstr(buffer,"server.default_page="))!=NULL){
	 strcpy(&serv->default_page[0], ptr+20);
	}
	else if((ptr=strstr(buffer,"server.cgi-bin="))!=NULL){
         if (strlen(ptr+15) >= sizeof(serv->cgi_bin)) {
             fprintf(stderr, "server.cgi-bin path is too long.\n");
             serv->cgi_bin[0] = 0;
         } else strcpy(serv->cgi_bin, ptr+15);
	}
	else if((ptr=strstr(buffer,"server.port="))!=NULL){
	 serv->port=atoi(ptr+12);
	}
	else if((ptr=strstr(buffer,"server.max.keep_alive.requests="))!=NULL){
	 serv->max_keep_alive_requests=atoi(ptr+31);
	}
	else if((ptr=strstr(buffer,"server.keep_alive.timeout="))!=NULL){
	 serv->keep_alive_timeout=atoi(ptr+26);
	}
	else if((ptr=strstr(buffer,"server.ssl.port="))!=NULL){
	 serv->ssl_port=atoi(ptr+16);
	}
	else if((ptr=strstr(buffer,"server.tls.port="))!=NULL){
	 serv->tls_port=atoi(ptr+16);
	}
	else if((ptr=strstr(buffer,"server.logfile="))!=NULL){
	 strcpy(&serv->logfile[0],ptr+15);
	}
	else if((ptr=strstr(buffer,"server.allow_dir_listning="))!=NULL){
	 strcpy(&serv->allow_dir_listing[0],ptr+26);
	}
	else if((ptr=strstr(buffer,"server.ssl.certpm="))!=NULL){
	 sprintf(&serv->cert[0],"%s/%s", chome, ptr+18);
	}
	else if((ptr=strstr(buffer,"server.ssl.keypm="))!=NULL){
	 sprintf(&serv->cert_key[0],"%s/%s", chome, ptr+17);
	}
	else if((ptr=strstr(buffer, "server.tls.certcrt="))!=NULL){
	 sprintf(&serv->certcrt[0],"%s", ptr+19);
	}
	else if((ptr=strstr(buffer, "server.tls.keycrt="))!=NULL){
	 sprintf(&serv->keycrt[0],"%s", ptr+18);
	}
	else if((ptr=strstr(buffer, "server.name="))!=NULL){
	 sprintf(&serv->server_name[0],"%s", ptr+12);
	}
	else if((ptr=strstr(buffer, "server.max_post_data="))!=NULL){
	 serv->max_post_data=atoi(ptr+21);
	}
	else if((ptr=strstr(buffer, "server.allow.http.put="))!=NULL){
	 strcpy(serv->allow_put, ptr+22);
	}
	else if((ptr=strstr(buffer, "server.allow.http.delete="))!=NULL){
	 strcpy(serv->allow_delete, ptr+25);
	}
	else if((ptr=strstr(buffer, "server.rest.path="))!=NULL){
	 strcpy(serv->rest_path, ptr+17);
	}
    }

    strcpy(&serv->workdir[0], chome);

    free(chome);
    free(buffer);
    return 0;
}

/* Strict, file-only realm definitions. No inline credentials or legacy hashes. */
static int read_auth_conf(FILE* fd, server_conf *serv){
    char line[1024];
    int count = 0, listed = 0, closed = 0;
    if (serv->auth[0]) {printf("1\n"); goto invalid;}
    while (fgets(line, sizeof(line), fd)) {
        if (!strchr(line, '\n') && !feof(fd)) {printf("2\n"); goto invalid;};
        clip(line);
        if (!strcmp(line, AUTH_CONF)) { closed = 1; break; }
        if (!line[0] || line[0] == '#') continue;
        if (!strncmp(line, "auth.realms=", 12)) {
            if (listed++) {printf("3\n"); goto invalid;}
            char *name = line+12;
            if (!*name) continue;
            for (;;) {
                char *comma = strchr(name, ',');
                if (comma) *comma = 0;
                if (!corny_username_valid(name) || count >= MAX_AUTH_REALMS-1) goto invalid;
                for (int i = 0; i < count; ++i)
                    if (!strcmp(serv->auth[i]->realm, name)) {printf("4\n"); goto invalid;}
                auth_conf *realm = calloc(1, sizeof(*realm));
                if (!realm) {printf("5\n"); goto invalid;}
                strcpy(realm->realm, name);
                serv->auth[count++] = realm;
                if (!comma) break;
                name = comma+1;
            }
        } else {
            int found = 0;
            for (int i = 0; i < count; ++i) {
                auth_conf *realm = serv->auth[i];
                char key[160];
                snprintf(key, sizeof(key), "auth.%s.path=", realm->realm);
                if (!strncmp(line, key, strlen(key))) {
                    char *path = line+strlen(key);
                    if (realm->path[0] || strlen(path) >= sizeof(realm->path) ||
                        !corny_auth_path_valid(path)) {printf("6\n"); goto invalid;}
                    #ifdef _WIN32
                    http_request test = {0};
                    if (corny_win_parse_target(path, &test)) {printf("7\n"); goto invalid;}
#endif
                    strcpy(realm->path, path);
                    size_t n = strlen(realm->path);
                    if (n > 1 && realm->path[n-1] == '/') realm->path[n-1] = 0;
                    found = 1; break;
                }
                snprintf(key, sizeof(key), "auth.%s.users=", realm->realm);
                if (!strncmp(line, key, strlen(key))) {
                    const char *file = line+strlen(key);
                    if (realm->password_file[0] || !corny_auth_file_valid(file)) {printf("8\n"); goto invalid;}
                    strcpy(realm->password_file, file);
                    found = 1; break;
                }
            }
            if (!found) goto invalid;
        }
    }
    if (!closed || !listed) goto invalid;
    for (int i = 0; i < count; ++i) {
        auth_conf *realm = serv->auth[i];
        if (!realm->path[0] || !realm->password_file[0]) goto invalid;
        for (int j = 0; j < i; ++j)
            if (corny_auth_prefix(realm->path, serv->auth[j]->path) &&
                corny_auth_prefix(serv->auth[j]->path, realm->path)) goto invalid;
    }
    return 0;
invalid:
    fprintf(stderr, "Invalid authentication configuration. Use named realms, absolute URL paths and safe relative .passwd paths (no traversal).\n");
    return -1;
}

user_endpoint* get_user_endpoint(char* argstr){

  int n = 0;
  char* token;
  char* ptr;
  char* arg = (char*)malloc(strlen(argstr)+1);
  FILE* fd;
  int r=0;
  long fd_len=0;
  strcpy(arg, argstr);

  user_endpoint* uep = (user_endpoint*)malloc(sizeof(user_endpoint));
  memset(uep,0,sizeof(user_endpoint));

  token = strtok(arg, ":");

   while((token = strtok(NULL, "%"))!=NULL){
    if(n==0){
      strcpy(uep->endpoint, token);
    }else if(n==1){
      if((ptr=strstr(token,"file:"))!=NULL){
        if((fd=fopen(ptr+5,"r"))!=NULL){
          fseek(fd,0,SEEK_END);
          fd_len=ftell(fd);
          fseek(fd,0,SEEK_SET);
          ptr = (char*)malloc(fd_len+1);
          r=fread(ptr,fd_len,1,fd);
          (void)(r);
          fclose(fd);
          strcpy(uep->response, ptr);
          free(ptr);
        }else fprintf(stderr,"Bad uep file\n");
      }else {
        strcpy(uep->response, token);
      }
    }else if(n==2){
      strcpy(uep->content_type, token);
    }
   n++;
  }
  /*
  if(uep->endpoint==NULL || uep->response==NULL){
        printf("User enpoint must have at least 'enpoint' and 'response' defined.\n");
        printf("Format: -uep:/myendpoint\%%{\\\"name\\\":\\\"value\\\"}\%%application/json\n");
        printf("Format: -uep:/myendpoint\%%file:myjson.js\%%application/json\n");
        printf("Supplied: -uep:%s %s %s\n", uep->endpoint, uep->response, uep->content_type);
        printf("No correct eup defined\n");
  }else{
        printf("Listening on endpoint:%s, reply %s\n", uep->endpoint, uep->content_type!=NULL?uep->content_type:"application/json");
  }*/

  free(arg);

 return uep;
}

void read_proxy_targets(FILE* fd, server_conf *serv){

    char* buffer = (char*)malloc(1024);
    char* ptr;
    int   n=0;
    while(fgets(buffer,1024,fd)!=NULL){

		if(strcmp(clip(buffer),VPROXYS_CONF)==0) break;
		if(buffer[0]=='#') continue;
		ptr=strtok(buffer,"=");
		if(ptr!=NULL){
		  serv->v_proxys[n]=(proxy_target*)malloc(sizeof(proxy_target));
		  memset(serv->v_proxys[n],0,sizeof(proxy_target));
		  strcpy(serv->v_proxys[n]->host,ptr);
		  ptr=strtok(NULL,":");
		  if(ptr!=NULL){
		    strcpy(serv->v_proxys[n]->proxy_host,ptr);
		    ptr=strtok(NULL,":");
		    serv->v_proxys[n]->proxy_port=atoi(ptr);
		  }
		  if((ptr=strtok(NULL,":"))!=NULL){
		    sprintf(serv->v_proxys[n]->type,"%s",ptr);
		  }else{
		    sprintf(serv->v_proxys[n]->type,"%s","http");
		  }
		}
		n++;
		serv->v_proxys[n]=NULL;
	}
	free(buffer);
}

void read_content_types(FILE* fd, server_conf *serv){

    char* buffer = (char*)malloc(1024);
    char* ptr;
    int   n=0;

    while(fgets(buffer,1024,fd)!=NULL){

	if(strcmp(clip(buffer),CONTENT_TYPE_CONF)==0) break;
	if(buffer[0]=='#') continue;

	if(buffer[0]=='.'){
	 ptr=strtok(buffer,"=");
	 if(ptr!=NULL){
	  serv->content_types[n]=(content_type*)malloc(sizeof(content_type));
	  memset(serv->content_types[n],0,sizeof(content_type));
	  strcpy(&serv->content_types[n]->file_ext[0], ptr);
	  ptr=strtok(NULL,"=");
	  if(ptr!=NULL){
	    strcpy(&serv->content_types[n]->content_type[0], ptr);
	  }
	  n++;
	 }
	}
	serv->content_types[n]=NULL;
    }

    free(buffer);
}


int read_cgi_bin(FILE* fd, server_conf* serv){

    char buffer[1024];
    int n = 0;
    if (serv->exec_c[0]) goto invalid;
    while (fgets(buffer, sizeof(buffer), fd)) {
        if (!strchr(buffer, '\n') && !feof(fd)) goto invalid;
        clip(buffer);
        if (!strcmp(buffer, CGI_BIN_CONF)) return 0;
        if (!buffer[0] || buffer[0] == '#') continue;
        if (buffer[0] != '.') continue;

        char *value = strchr(buffer, '=');
        if (!value) goto invalid;
        *value++ = '\0';
        if (strlen(buffer) >= sizeof(((cgi_exec*)0)->ext) ||
            !*value || strlen(value) >= sizeof(((cgi_exec*)0)->exec) ||
            n >= MAX_EXEC_DEF - 1) goto invalid;
        cgi_exec *entry = calloc(1, sizeof(*entry));
        if (!entry) goto invalid;
        strcpy(entry->ext, buffer);
        strcpy(entry->exec, value);
        serv->exec_c[n++] = entry;
        serv->exec_c[n] = NULL;
    }

invalid:
    fprintf(stderr, "Invalid or unterminated [cgi_exec_conf] section.\n");
    return -1;
}


void read_vhosts(FILE* fd, server_conf* serv){

	int n = 0;
	char* buffer = (char*)malloc(1024);
	char* mem = (char*)malloc(1024);
	char* tmp = (char*)malloc(256);
	char* ptr;

   	while(fgets(buffer,1024,fd)!=NULL){

	  if(strcmp(clip(buffer),VHOSTS_CONF)==0) break;
	  if(buffer[0]=='#') continue;
	  if(strlen(buffer)==0) continue;

	  strcpy(mem, buffer);
  	  serv->v_hosts[n] = (virtual_host*)malloc(sizeof(virtual_host));
	  memset(serv->v_hosts[n],0,sizeof(virtual_host));
	   if((ptr=strtok(mem,"/"))!=NULL){
	     strcpy(&serv->v_hosts[n]->name[0],ptr);
	     if((ptr=strtok(NULL,"/"))!=NULL){
	     	strcpy(&serv->v_hosts[n]->path[0],ptr);
	     }
	   }
	n++;
	}
	serv->v_hosts[n]=NULL;

	free(mem);
	free(buffer);
	free(tmp);
}

void read_vfiles(FILE* fd, server_conf* serv){

        int n = 0;
        char* buffer = (char*)malloc(1024);
        char* mem = (char*)malloc(1024);
        char* tmp = (char*)malloc(256);
        char* ptr;

        while(fgets(buffer,1024,fd)!=NULL){

          if(strcmp(clip(buffer),VHOSTS_FILES)==0) break;
          if(buffer[0]=='#') continue;
          if(strlen(buffer)==0) continue;

          strcpy(mem, buffer);
          serv->v_files[n] = (virtual_files*)malloc(sizeof(virtual_files));
          memset(serv->v_files[n],0,sizeof(virtual_files));
           if((ptr=strtok(mem," "))!=NULL){
             strcpy(&serv->v_files[n]->name[0],ptr);
             if((ptr=strtok(NULL," "))!=NULL){
                strcpy(&serv->v_files[n]->path[0],ptr);
             }
             if((ptr=strtok(NULL," "))!=NULL){
                strcpy(&serv->v_files[n]->file[0],ptr);
             }
           }
        n++;
        }
        serv->v_files[n]=NULL;

        free(mem);
        free(buffer);
        free(tmp);
}

void add_user_endpoint(user_endpoint* user_ep, server_conf* serv){

	int n = 0;

	while(serv->uep[n++]!=NULL){
	}
	serv->uep[n]=user_ep;
	serv->uep[n+1]=NULL;

	n=0;
	while(serv->uep[n++]!=NULL){
	  printf("uep:%s\n", serv->uep[n]->endpoint);
	}

}



void read_user_endpoints(FILE* fd, server_conf* serv){

        int n = 0;
        char buffer[1024];
        char mem[1024];
        char* ptr;

        while(fgets(buffer,1024,fd)!=NULL){

          if(strcmp(clip(buffer),UEP_CONF)==0) break;
          if(buffer[0]=='#') continue;
          if(strlen(buffer)==0) continue;

          strcpy(mem, buffer);
	  serv->uep[n] = (user_endpoint*)malloc(sizeof(user_endpoint));
	  memset(serv->uep[n],0,sizeof(user_endpoint));

	  ptr = strtok(mem,"%");

	  if(ptr!=NULL){
	    strcpy(serv->uep[n]->endpoint,ptr);
	    if((ptr=strtok(NULL,"%"))!=NULL){
	      strcpy(serv->uep[n]->response,ptr);
	      if((ptr=strtok(NULL,"%"))!=NULL){
	        strcpy(serv->uep[n]->content_type,ptr);
	      }else strcpy(serv->uep[n]->content_type,"application/json");
	    }
	  }
	n++;
      }
      serv->uep[n]=NULL;
}

void free_conf(server_conf* serv){


	int n = 0;
	while(serv->v_proxys[n]!=NULL){
	  free(serv->v_proxys[n]);
	  n++;
	}
	n=0;
	while(serv->content_types[n]!=NULL){
	  free(serv->content_types[n]);
	  n++;
	}
	n=0;
	while(serv->exec_c[n]!=NULL){
	  free(serv->exec_c[n]);
	  n++;
	}
	n=0;
	while(serv->auth[n]!=NULL){
	  free(serv->auth[n]);
	  n++;
	}
	n=0;
	while(serv->v_hosts[n]!=NULL){
	  free(serv->v_hosts[n]);
	  n++;
	}
	n=0;
	while(serv->v_files[n]!=NULL){
	  free(serv->v_files[n]);
	  n++;
	}
	n=0;
	while(serv->uep[n]!=NULL){
	  free(serv->uep[n]);
	  n++;
	}

	memset(serv,0,sizeof(server_conf));
}

int init_conf(const char* conf_file, server_conf* serv){

    char* buffer = (char*)malloc(1024);
    FILE* fd;
    if((fd=fopen(conf_file,"r"))!=NULL){
	while((fgets(buffer,1024,fd))!=NULL){
	  if(strcmp(clip(buffer),SERVER_CONF)==0) {
            if (read_server_conf(fd,serv)) { fclose(fd); free(buffer); return -1; }
        }
	  else if(strcmp(clip(buffer),AUTH_CONF)==0) {
            if (read_auth_conf(fd,serv)) { fclose(fd); free(buffer); return -1; }
        }
	  else if(strcmp(clip(buffer),CONTENT_TYPE_CONF)==0) read_content_types(fd,serv);
	  else if(strcmp(clip(buffer),CGI_BIN_CONF)==0) {
            if (read_cgi_bin(fd,serv)) {
                fclose(fd);
                free(buffer);
                return -1;
            }
        }
	  else if(strcmp(clip(buffer),VHOSTS_CONF)==0) read_vhosts(fd,serv);
	  else if(strcmp(clip(buffer),VHOSTS_FILES)==0) read_vfiles(fd,serv);
	  else if(strcmp(clip(buffer),VPROXYS_CONF)==0) read_proxy_targets(fd,serv);
	  else if(strcmp(clip(buffer),UEP_CONF)==0) read_user_endpoints(fd,serv);
	}
     fclose(fd);
    }else{
     fprintf(stderr,"Bad conf file:%s\n", conf_file);
     free(buffer);
     return -1;
    }

    free(buffer);
    if (!serv->bind_address[0]) {
#ifdef _WIN32
        strcpy(serv->bind_address, "127.0.0.1");
#else
        /* Preserve existing Linux deployments that omit the new setting. */
        strcpy(serv->bind_address, "0.0.0.0");
#endif
    }

 return 0;
}

void reload_conf(const char* conf_file, server_conf* serv){

	server_conf next = {0};
    if (init_conf(conf_file, &next) != 0) {
        free_conf(&next);
        fprintf(stderr, "Configuration reload rejected; retaining previous configuration.\n");
        return;
    }
    free_conf(serv);
    *serv = next;

}




