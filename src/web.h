#ifndef PLAYTIME_WEB_H
#define PLAYTIME_WEB_H
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>

#include <ctype.h>
#include <dirent.h>
#include "web_page.h"

#ifndef WEB_PORT
#define WEB_PORT 8788
#endif
#define MAX_PROFILES 128
#define HTTP_MAX 8192
#define WEB_POLL_MS 500
#define WEB_RESUME_GAP_MS 8000
typedef struct { uint32_t id; int m[7]; char name[96]; } profile_row;
typedef struct {
    uint32_t user; int day, weekday, game, counting;
    unsigned seconds; char title[64], game_name[GAME_NAME_SIZE];
    size_t count; profile_row profiles[MAX_PROFILES];
} web_snapshot;
static web_snapshot snapshot;
static pthread_mutex_t snapshot_lock=PTHREAD_MUTEX_INITIALIZER;
static char web_key[65];
static pthread_t web_thread;
static int web_started;
static int web_stop;
extern int sceUserServiceGetUserName(uint32_t, char *, size_t);
extern int sceUserServiceGetLoginUserIdList(uint32_t [4]);

static int valid_id(uint32_t id) { return id!=0 && id!=UINT32_MAX; }
static int parse_id(const char *str,uint32_t *id) {
    size_t n=strlen(str);
    if(n<1||n>8) return -1;
    for(size_t i=0;i<n;i++) if(!isxdigit((unsigned char)str[i])) return -1;
    *id=(uint32_t)strtoul(str,NULL,16);
    return valid_id(*id)?0:-1;
}
static int parse_schedule(const char *line,profile_row *p) {
    char id[16], extra; int m[7];
    if(sscanf(line,"%15s %d %d %d %d %d %d %d %c",id,&m[0],&m[1],&m[2],
             &m[3],&m[4],&m[5],&m[6],&extra)!=8||parse_id(id,&p->id)!=0) return -1;
    for(int i=0;i<7;i++) if(m[i]<-1||m[i]>MAX_DAILY_MINUTES) return -1;
    memcpy(p->m,m,sizeof m); return 0;
}
static profile_row *find_row(profile_row *rows,size_t *n,uint32_t id) {
    for(size_t i=0;i<*n;i++) if(rows[i].id==id) return &rows[i];
    if(*n>=MAX_PROFILES||!valid_id(id)) return NULL;
    profile_row *p=&rows[(*n)++];
    memset(p,0,sizeof *p); p->id=id;
    for(int i=0;i<7;i++) p->m[i]=-1;
    return p;
}
static int read_schedules(profile_row *rows,size_t *n) {
    FILE *f=fopen(DATA_DIR "/limits.txt","r");
    if(!f) return errno==ENOENT?0:-1;
    char line[256]; int result=0;
    while(fgets(line,sizeof line,f)) {
        char *s=line; while(isspace((unsigned char)*s)) s++;
        if(!*s||*s=='#') continue;
        profile_row p={0};
        if(parse_schedule(s,&p)!=0) { result=-1; break; }
        profile_row *r=find_row(rows,n,p.id);
        if(!r) { result=-1; break; }
        memcpy(r->m,p.m,sizeof p.m);
    }
    if(ferror(f)) result=-1;
    fclose(f); return result;
}
static int update_schedule(const char *body) {
    profile_row p={0},rows[MAX_PROFILES]={0}; size_t n=0;
    if(parse_schedule(body,&p)!=0) return -2;
    if(read_schedules(rows,&n)!=0) return -1;
    profile_row *r=find_row(rows,&n,p.id);
    if(!r) return -1;
    memcpy(r->m,p.m,sizeof p.m);
    char buf[MAX_PROFILES*48+1]; size_t used=0;
    for(size_t i=0;i<n;i++) {
        r=&rows[i];
        int k=snprintf(buf+used,sizeof buf-used,"%08x %d %d %d %d %d %d %d\n",
            (unsigned)r->id,r->m[0],r->m[1],r->m[2],r->m[3],r->m[4],r->m[5],r->m[6]);
        if(k<0||(size_t)k>=sizeof buf-used) return -1;
        used+=(size_t)k;
    }
    return atomic_write(DATA_DIR "/limits.txt",buf);
}
/* Called by monitor only. All service calls stay on the monitor thread. */
static void web_publish(uint32_t user,int day,int weekday,int game,const char *title,
                        const char *game_name,int counting,unsigned seconds,int scan) {
    profile_row local[MAX_PROFILES]={0}; size_t n=0;
    if(scan) {
        if(valid_id(user)) find_row(local,&n,user);
        uint32_t logged_in[4]={0};
        if(sceUserServiceGetLoginUserIdList(logged_in)==0) {
            for(size_t i=0;i<sizeof logged_in/sizeof *logged_in;i++) find_row(local,&n,logged_in[i]);
        }
        DIR *d=opendir("/user/home");
        if(d) {
            struct dirent *e;
            while((e=readdir(d))) {
                uint32_t id;
                if(strlen(e->d_name)==8&&parse_id(e->d_name,&id)==0) find_row(local,&n,id);
            }
            closedir(d);
        }
        read_schedules(local,&n);
        for(size_t i=0;i<n;i++) {
            char name[96]={0};
            if(sceUserServiceGetUserName(local[i].id,name,sizeof name)==0) {
                name[sizeof name-1]=0; snprintf(local[i].name,sizeof local[i].name,"%s",name);
            }
        }
    }
    pthread_mutex_lock(&snapshot_lock);
    snapshot.user=user; snapshot.day=day; snapshot.weekday=weekday;
    snapshot.game=game; snapshot.counting=counting; snapshot.seconds=seconds;
    snprintf(snapshot.title,sizeof snapshot.title,"%s",title);
    snprintf(snapshot.game_name,sizeof snapshot.game_name,"%s",game_name);
    if(scan) { snapshot.count=n; memcpy(snapshot.profiles,local,n*sizeof *local); }
    pthread_mutex_unlock(&snapshot_lock);
}
static int played_seconds(const web_snapshot *s,uint32_t id,int day,unsigned *seconds) {
    *seconds=0;
    if(!day) return 0;
    if(s->counting&&s->user==id&&s->day==day) {
        *seconds=s->seconds;
        return 0;
    }
    counter saved;
    int rc=load(&saved,id,day,-1);
    *seconds=saved.seconds;
    return rc;
}
static const char *extend_time(const char *body,time_t wall) {
    char id_text[16],date[16],amount[16],extra;
    uint32_t id;
    if(sscanf(body,"%15s %15s %15s %c",id_text,date,amount,&extra)!=3||
       parse_id(id_text,&id)!=0||strlen(date)!=8||
       strspn(date,"0123456789")!=8||strlen(amount)>4||
       strspn(amount,"0123456789")!=strlen(amount)) {
        return "invalid_extension";
    }
    int minutes=atoi(amount);
    if(minutes<1||minutes>MAX_DAILY_MINUTES) return "invalid_extension";

    int weekday,day=calendar_day(wall,&weekday);
    if(!day||day!=atoi(date)) return "date_changed";
    int limit=limit_for(id,weekday);
    if(limit<0) return "unlimited";

    web_snapshot s;
    pthread_mutex_lock(&snapshot_lock); s=snapshot; pthread_mutex_unlock(&snapshot_lock);
    int extension=read_extension(id,day);
    unsigned played;
    if(extension<0||played_seconds(&s,id,day,&played)!=0) return "storage";
    int used=(int)played;
    int effective=limit+extension;
    int new_extension=(used>effective?used:effective)-limit+minutes*60;
    if(new_extension>MAX_EXTRA_SECONDS) return "extension_cap";

    char path[160],value[16];
    extension_path(path,sizeof path,id,day);
    snprintf(value,sizeof value,"%d\n",new_extension);
    return atomic_write(path,value)==0?NULL:"storage";
}
static size_t json_string(char *out,size_t cap,const char *s) {
    size_t n=0;
    if(cap<3) return 0;
    out[n++]='"';
    for(;*s;s++) {
        unsigned char c=(unsigned char)*s;
        if(c=='"'||c=='\\') {
            if(n+3>=cap) return 0;
            out[n++]='\\'; out[n++]=(char)c;
        } else if(c<32) {
            if(n+7>=cap) return 0;
            snprintf(out+n,cap-n,"\\u%04x",(unsigned)c); n+=6;
        } else {
            if(n+2>=cap) return 0;
            out[n++]=(char)c;
        }
    }
    out[n++]='"'; out[n]=0; return n;
}
static int make_status(char *out,size_t cap) {
    web_snapshot s;
    pthread_mutex_lock(&snapshot_lock); s=snapshot; pthread_mutex_unlock(&snapshot_lock);
    if(read_schedules(s.profiles,&s.count)!=0) return -1;
    if(valid_id(s.user)) find_row(s.profiles,&s.count,s.user);
    char title[400],game_name[6*GAME_NAME_SIZE+3],date[64];
    if(!json_string(title,sizeof title,s.title)||
       !json_string(game_name,sizeof game_name,s.game_name)) return -1;
    snprintf(date,sizeof date,"%04d-%02d-%02d",s.day/10000,s.day/100%100,s.day%100);
    int k=snprintf(out,cap,"{\"date\":\"%s\",\"weekday\":%d,\"active\":\"%08x\","
           "\"game\":%s,\"title\":%s,\"gameName\":%s,\"profiles\":[",
           date,s.weekday,(unsigned)s.user,s.game?"true":"false",title,game_name);
    if(k<0||(size_t)k>=cap) return -1;
    size_t used=(size_t)k;
    for(size_t i=0;i<s.count;i++) {
        profile_row *p=&s.profiles[i];
        char name[600], fallback[16]; snprintf(fallback,sizeof fallback,"%08x",(unsigned)p->id);
        if(!json_string(name,sizeof name,p->name[0]?p->name:fallback)) return -1;
        unsigned sec;
        played_seconds(&s,p->id,s.day,&sec);
        int extension=s.day?read_extension(p->id,s.day):0;
        if(extension<0) return -1;
        int base=p->m[s.weekday];
        int limit=base<0?-1:base*60+extension;
        k=snprintf(out+used,cap-used,"%s{\"id\":\"%08x\",\"name\":%s,\"seconds\":%u,"
           "\"limitSeconds\":%d,\"extensionSeconds\":%d,\"limits\":[%d,%d,%d,%d,%d,%d,%d]}",
           i?",":"",(unsigned)p->id,name,sec,limit,extension,p->m[0],p->m[1],p->m[2],p->m[3],p->m[4],p->m[5],p->m[6]);
        if(k<0||(size_t)k>=cap-used) return -1;
        used+=(size_t)k;
    }
    if(cap-used<3) return -1;
    memcpy(out+used,"]}",3); return 0;
}
static int key_valid(const char *k) {
    if(strlen(k)!=64) return 0;
    unsigned diff=0;
    for(size_t i=0;i<64;i++) diff|=(unsigned char)k[i]^(unsigned char)web_key[i];
    return diff==0;
}
static int init_key(void) {
    web_key[0]=0;
    FILE *f=fopen(DATA_DIR "/web-key.txt","r");
    if(!f) return errno==ENOENT?0:-1;
    char buf[68];
    size_t len=fread(buf,1,sizeof buf-1,f);
    int ok=feof(f)&&!ferror(f);
    fclose(f);
    if(!ok) return -1;
    if(len&&buf[len-1]=='\n') len--;
    if(len&&buf[len-1]=='\r') len--;
    if(len!=64) return -1;
    buf[len]=0;
    if(strspn(buf,"0123456789abcdefABCDEF")!=64) return -1;
    memcpy(web_key,buf,sizeof web_key);
    return 0;
}
static int64_t web_ms(void) {
    struct timespec t; if(clock_gettime(CLOCK_MONOTONIC,&t)!=0) return -1;
    return (int64_t)t.tv_sec*1000+t.tv_nsec/1000000;
}
static int wait_socket(int fd,short ev,int64_t deadline) {
    for(;;) {
        int64_t now=web_ms(),remaining=deadline-now;
        if(now<0||remaining<=0) return -1;
        struct pollfd p={.fd=fd,.events=ev};
        int rc=poll(&p,1,(int)remaining);
        if(rc<0&&errno==EINTR) continue;
        return rc>0&&(p.revents&ev)?0:-1;
    }
}
static int send_all(int fd,const char *p,size_t n,int64_t deadline) {
    while(n) {
        if(wait_socket(fd,POLLOUT,deadline)!=0) return -1;
        ssize_t k=send(fd,p,n,0);
        if(k<0&&(errno==EINTR||errno==EAGAIN||errno==EWOULDBLOCK)) continue;
        if(k<=0) return -1;
        p+=k;n-=(size_t)k;
    }
    return 0;
}
static void respond(int fd,int code,const char *type,const char *body) {
    const char *reason=code==200?"OK":code==400?"Bad Request":code==401?"Unauthorized":
        code==403?"Forbidden":code==404?"Not Found":code==409?"Conflict":"Internal Server Error";
    char hdr[1024]; size_t n=strlen(body);
    int k=snprintf(hdr,sizeof hdr,"HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Connection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
        "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
        "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'\r\n\r\n",
        code,reason,type,n);
    int64_t dl=web_ms()+3000;
    if(k>0&&(size_t)k<sizeof hdr&&send_all(fd,hdr,(size_t)k,dl)==0) send_all(fd,body,n,dl);
}
static int ascii_eq(const char *a,const char *b) {
    while(*a&&*b) { if(tolower((unsigned char)*a++)!=tolower((unsigned char)*b++)) return 0; }
    return *a==*b;
}
static int local_peer(uint32_t ip) {
    ip=ntohl(ip);
    return (ip>>24)==10||(ip>>24)==127||(ip>>16)==0xc0a8||(ip>>20)==0xac1;
}
/* Avoid serving unauthenticated data to an arbitrary DNS name resolving to the PS5. */
static int local_host(char *host) {
    char *port=strchr(host,':');
    if(port) {
        *port++=0;
        size_t n=strlen(port);
        if(!n||n>5||strspn(port,"0123456789")!=n) return 0;
    }
    struct in_addr address;
    return ascii_eq(host,"localhost")||
        (inet_pton(AF_INET,host,&address)==1&&local_peer(address.s_addr));
}
static void handle_client(int fd) {
    char req[HTTP_MAX+1],method[8],path[128],version[16],key[96]={0};
    char *host=NULL;
    size_t n=0,header_n=0,len=0;
    int has_len=0,has_key=0,write_request=0;
    int64_t dl=web_ms()+3000;
    while(n<HTTP_MAX) {
        if(wait_socket(fd,POLLIN,dl)!=0) return;
        ssize_t k=recv(fd,req+n,HTTP_MAX-n,0);
        if(k<0&&(errno==EINTR||errno==EAGAIN||errno==EWOULDBLOCK)) continue;
        if(k<=0) return;
        if(memchr(req+n,0,(size_t)k)) goto bad;
        n+=(size_t)k; req[n]=0;
        char *end=strstr(req,"\r\n\r\n");
        if(end) { header_n=(size_t)(end-req)+4; break; }
    }
    if(!header_n) goto bad;
    char *line=strstr(req,"\r\n");
    if(!line) goto bad;
    *line=0; char extra;
    if(sscanf(req,"%7s %127s %15s %c",method,path,version,&extra)!=3||
       (strcmp(version,"HTTP/1.1")&&strcmp(version,"HTTP/1.0"))) goto bad;
    line+=2;
    while(line<req+header_n-2) {
        char *end=strstr(line,"\r\n"); if(!end) goto bad;
        *end=0;
        char *colon=strchr(line,':'); if(!colon) goto bad;
        *colon=0; char *v=colon+1; while(*v==' '||*v=='\t') v++;
        if(ascii_eq(line,"Content-Length")) {
            if(has_len++||!*v) goto bad;
            for(char *p=v;*p;p++) { if(*p<'0'||*p>'9'||len>HTTP_MAX) goto bad; len=len*10+(size_t)(*p-'0'); }
            if(len>256) goto bad;
        } else if(ascii_eq(line,"Transfer-Encoding")) goto bad;
        else if(ascii_eq(line,"X-Playtime-Key")) {
            if(has_key++||strlen(v)>=sizeof key) goto bad;
            strcpy(key,v);
        } else if(ascii_eq(line,"Host")) {
            if(host) goto bad;
            host=v;
        } else if(ascii_eq(line,"X-Playtime-Request")) {
            if(strcmp(v,"1")) goto bad;
            write_request=1;
        }
        line=end+2;
    }
    if(!strcmp(method,"GET")&&!strcmp(path,"/")) {
        respond(fd,200,"text/html; charset=utf-8",web_page); return;
    }
    if(web_key[0]&&!key_valid(key)) {
        respond(fd,401,"application/json","{\"error\":\"unauthorized\"}");
        return;
    }
    if(!web_key[0]&&(!host||!local_host(host)||(!strcmp(method,"POST")&&!write_request))) {
        respond(fd,403,"application/json","{\"error\":\"local_request_required\"}");
        return;
    }
    if(!strcmp(method,"GET")&&!strcmp(path,"/api/status")) {
        char *body=malloc(128*1024);
        if(body&&make_status(body,128*1024)==0) respond(fd,200,"application/json; charset=utf-8",body);
        else respond(fd,500,"application/json","{\"error\":\"status\"}");
        free(body); return;
    }
    int is_extension=!strcmp(path,"/api/extend");
    if(!strcmp(method,"POST")&&(is_extension||!strcmp(path,"/api/limits"))) {
        if(!has_len||!len||header_n+len>HTTP_MAX) goto bad;
        while(n<header_n+len) {
            if(wait_socket(fd,POLLIN,dl)!=0) return;
            ssize_t k=recv(fd,req+n,header_n+len-n,0);
            if(k<0&&(errno==EINTR||errno==EAGAIN||errno==EWOULDBLOCK)) continue;
            if(k<=0) return;
            if(memchr(req+n,0,(size_t)k)) goto bad;
            n+=(size_t)k;
        }
        req[header_n+len]=0;
        if(is_extension) {
            const char *error=extend_time(req+header_n,time(NULL));
            if(!error) respond(fd,200,"application/json","{\"ok\":true}");
            else {
                int code=!strcmp(error,"storage")?500:!strcmp(error,"invalid_extension")?400:409;
                char body[80];
                snprintf(body,sizeof body,"{\"error\":\"%s\"}",error);
                respond(fd,code,"application/json",body);
            }
        } else {
            int rc=update_schedule(req+header_n);
            respond(fd,rc==0?200:rc==-2?400:500,"application/json",rc==0?"{\"ok\":true}":"{\"error\":\"schedule\"}");
        }
        return;
    }
    respond(fd,404,"application/json","{\"error\":\"not found\"}"); return;
bad:
    respond(fd,400,"application/json","{\"error\":\"bad request\"}");
}
static int web_stopping(void) {
    pthread_mutex_lock(&snapshot_lock);
    int quit=web_stop;
    pthread_mutex_unlock(&snapshot_lock);
    return quit;
}
static int web_listen(void) {
    int fd=socket(AF_INET,SOCK_STREAM,0);
    if(fd<0) return -1;
    int one=1,flags=fcntl(fd,F_GETFL,0);
    struct sockaddr_in a={0};
    a.sin_family=AF_INET;a.sin_addr.s_addr=htonl(INADDR_ANY);a.sin_port=htons(WEB_PORT);
    if(flags<0||fcntl(fd,F_SETFL,flags|O_NONBLOCK)!=0||
       setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one)!=0||
       bind(fd,(struct sockaddr*)&a,sizeof a)!=0||listen(fd,8)!=0) {
        int error=errno;
        close(fd);
        errno=error;
        return -1;
    }
    return fd;
}
static void web_serve(int listener) {
    int64_t previous_ms=web_ms();
    time_t previous_wall=time(NULL);
    while(!web_stopping()) {
        struct pollfd p={.fd=listener,.events=POLLIN};
        int ready=poll(&p,1,WEB_POLL_MS);
        int error=errno;
        int64_t now_ms=web_ms();
        time_t now_wall=time(NULL);
        /* Wall time also detects a pause when the monotonic clock stops in rest mode. */
        if((previous_ms>=0&&now_ms>=0&&(now_ms<previous_ms||now_ms-previous_ms>WEB_RESUME_GAP_MS))||
           (previous_wall!=(time_t)-1&&now_wall!=(time_t)-1&&
            (now_wall<previous_wall||difftime(now_wall,previous_wall)>WEB_RESUME_GAP_MS/1000))) return;
        previous_ms=now_ms;
        previous_wall=now_wall;
        if((ready<0&&error!=EINTR)||(p.revents&(POLLERR|POLLHUP|POLLNVAL))) return;
        if(ready<=0||!(p.revents&POLLIN)) continue;

        struct sockaddr_in addr;
        socklen_t alen=sizeof addr;
        int fd=accept(listener,(struct sockaddr*)&addr,&alen);
        if(fd<0) {
            if(errno==EINTR||errno==EAGAIN||errno==EWOULDBLOCK||errno==ECONNABORTED) continue;
            return;
        }
        int flags=fcntl(fd,F_GETFL,0);
        if(local_peer(addr.sin_addr.s_addr)&&flags>=0&&fcntl(fd,F_SETFL,flags|O_NONBLOCK)==0) handle_client(fd);
        close(fd);
    }
}
static void *web_worker(void *unused) {
    (void)unused;
    int last_error=0;
    while(!web_stopping()) {
        int fd=web_listen();
        if(fd<0) {
            if(errno!=last_error) {
                last_error=errno;
                perror("Web listener unavailable, retrying");
            }
        } else {
            last_error=0;
            printf("Web interface: port %d\n",WEB_PORT);
            web_serve(fd);
            close(fd);
            if(!web_stopping()) puts("Web listener interrupted, reopening");
        }
        if(!web_stopping()) sleep(1);
    }
    return NULL;
}
static int web_start(void) {
    if(init_key()!=0) return -1;
    web_stop=0;
    if(pthread_create(&web_thread,NULL,web_worker,NULL)!=0) return -1;
    web_started=1;
    return 0;
}
static void web_shutdown(void) {
    if(!web_started) return;
    pthread_mutex_lock(&snapshot_lock); web_stop=1; pthread_mutex_unlock(&snapshot_lock);
    pthread_join(web_thread,NULL);
    web_started=0;
}
#endif
