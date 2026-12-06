#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/socket.h>
#include <time.h>

static uint16_t test_port;
static atomic_int listener_attempts, wall_offset;
static int tracked_socket(int domain,int type,int protocol) {
    atomic_fetch_add(&listener_attempts,1);
    return socket(domain,type,protocol);
}
static time_t test_time(time_t *out) {
    time_t wall=time(NULL)+atomic_load(&wall_offset);
    if(out) *out=wall;
    return wall;
}

#define DATA_DIR "./test-state"
#define METADATA_ROOT "./test-metadata"
#define WEB_PORT test_port
#define socket tracked_socket
#define time test_time
#define main payload_main
#include "../src/main.c"
#undef main
#undef time
#undef socket
static int toasts;
int sceUserServiceInitialize(void *p) { (void)p; return 0; }
int sceUserServiceGetUserName(uint32_t u,char *name,size_t n) {
    snprintf(name,n,"%s",u==1?"Алекс":"Мария"); return 0;
}
int sceUserServiceGetLoginUserIdList(uint32_t users[4]) { users[0]=1; users[1]=2; return 0; }
int sceUserServiceGetForegroundUser(uint32_t *u) { *u=1; return 0; }
int sceSystemServiceGetAppIdOfRunningBigApp(void) { return 1; }
int sceLncUtilGetAppTitleId(int a,char *t) { (void)a; strcpy(t,"PPSA12345"); return 0; }
int sceKernelSendNotificationRequest(int a,void *b,size_t c,int d) {
    (void)a;(void)b;(void)c;(void)d; toasts++; return 0;
}
static void check_http(const char *request,const char *expected) {
    int sv[2]; assert(socketpair(AF_UNIX,SOCK_STREAM,0,sv)==0);
    assert(send(sv[0],request,strlen(request),0)==(ssize_t)strlen(request));
    handle_client(sv[1]); close(sv[1]);
    char buf[65536]; size_t n=0;
    while(n<sizeof buf-1) {
        ssize_t k=recv(sv[0],buf+n,sizeof buf-1-n,0);
        if(k<0&&errno==EINTR) continue;
        if(k<=0) break;
        n+=(size_t)k;
    }
    close(sv[0]); buf[n]=0; assert(strstr(buf,expected));
}
static void post_request(const char *path,const char *headers,const char *body,const char *expected) {
    char req[512];
    int n=snprintf(req,sizeof req,"POST %s HTTP/1.1\r\nHost: 192.168.2.10:8788\r\n"
        "Content-Length: %zu\r\n%s\r\n%s",path,strlen(body),headers,body);
    assert(n>0&&(size_t)n<sizeof req);
    check_http(req,expected);
}
static void check_game_names(void) {
    char name[GAME_NAME_SIZE];
    assert(ps5_game_name("{\"ignore\":[{\"titleName\":\"Wrong\"}],\"localizedParameters\":{"
                         "\"defaultLanguage\":\"en-US\",\"en-US\":{\"titleName\":\"Default\"},"
                         "\"ru-RU\":{\"titleName\":\"\\u0418гра \\\"Демо\\\" \\uD83C\\uDFAE\"}}}",name));
    assert(!strcmp(name,"Игра \"Демо\" 🎮"));
    assert(ps5_game_name("{\"localizedParameters\":{\"defaultLanguage\":\"de-DE\","
                         "\"de-DE\":{\"titleName\":\"Beispiel\"},"
                         "\"en-US\":{\"titleName\":\"Default\"}}}",name));
    assert(!strcmp(name,"Beispiel"));
    assert(!ps5_game_name("{\"localizedParameters\":{\"ru-RU\":{\"titleName\":\"\\uD800\"}}}",name));

    unsigned char sfo[]={
        0,'P','S','F', 1,1,0,0, 36,0,0,0, 42,0,0,0, 1,0,0,0,
        0,0,4,2, 9,0,0,0, 9,0,0,0, 0,0,0,0,
        'T','I','T','L','E',0, 'P','S','4',' ','G','a','m','e',0
    };
    assert(ps4_game_name(sfo,sizeof sfo,name) && !strcmp(name,"PS4 Game"));
    assert(!ps4_game_name(sfo,sizeof sfo-1,name));
    sfo[12]=255;
    assert(!ps4_game_name(sfo,sizeof sfo,name));

    assert(mkdir(METADATA_ROOT,0700)==0);
    assert(mkdir(METADATA_ROOT "/user",0700)==0);
    assert(mkdir(METADATA_ROOT "/user/appmeta",0700)==0);
    assert(mkdir(METADATA_ROOT "/user/appmeta/PPSA12345",0700)==0);
    assert(atomic_write(METADATA_ROOT "/user/appmeta/PPSA12345/param.json",
                        "{\"localizedParameters\":{\"en-US\":{\"titleName\":\"Demo Game\"}}}")==0);
    read_game_name("PPSA12345",name);
    assert(!strcmp(name,"Demo Game"));
    read_game_name("PPSA99999",name);
    assert(!name[0]);
}
static void wait_for_listener_attempt(int count) {
    int64_t deadline=web_ms()+5000;
    while(atomic_load(&listener_attempts)<count&&web_ms()<deadline) usleep(20000);
    assert(atomic_load(&listener_attempts)>=count);
}
static void check_tcp_listener(const struct sockaddr_in *address) {
    int64_t deadline=web_ms()+5000;
    int fd=-1;
    while(web_ms()<deadline) {
        fd=socket(AF_INET,SOCK_STREAM,0);
        assert(fd>=0);
        if(connect(fd,(const struct sockaddr *)address,sizeof *address)==0) break;
        close(fd);
        fd=-1;
        usleep(20000);
    }
    assert(fd>=0);
    const char request[]="GET /api/status HTTP/1.1\r\nHost: localhost\r\n\r\n";
    assert(send(fd,request,sizeof request-1,0)==sizeof request-1);
    char response[256]={0};
    size_t used=0;
    deadline=web_ms()+3000;
    while(!strchr(response,'\n')&&used<sizeof response-1) {
        assert(wait_socket(fd,POLLIN,deadline)==0);
        ssize_t n=recv(fd,response+used,sizeof response-1-used,0);
        assert(n>0);
        used+=(size_t)n;
    }
    assert(strstr(response,"401 Unauthorized"));
    close(fd);
}
static void check_web_recovery(void) {
    struct sockaddr_in address={.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    socklen_t address_size=sizeof address;
    int blocker=socket(AF_INET,SOCK_STREAM,0);
    assert(blocker>=0);
    assert(bind(blocker,(struct sockaddr *)&address,sizeof address)==0);
    assert(getsockname(blocker,(struct sockaddr *)&address,&address_size)==0);
    assert(listen(blocker,1)==0);
    test_port=ntohs(address.sin_port);

    assert(web_start()==0);
    /* Two failed attempts while the port is occupied prove that binding is retried. */
    wait_for_listener_attempt(2);
    close(blocker);
    check_tcp_listener(&address);

    int previous_attempts=atomic_load(&listener_attempts);
    atomic_store(&wall_offset,WEB_RESUME_GAP_MS/1000+5);
    wait_for_listener_attempt(previous_attempts+1);
    check_tcp_listener(&address);
    web_shutdown();
    atomic_store(&wall_offset,0);
}
int main(void) {
    check_game_names();
    assert(mkdir(DATA_DIR,0700)==0 || errno==EEXIST);
    assert(atomic_write(DATA_DIR "/limits.txt","00000001 60 60 60 60 60 120 -1\n")==0);
    assert(limit_for(1,0)==3600 && limit_for(1,5)==7200);
    assert(limit_for(1,6)==-1 && limit_for(2,0)==-1);
    counter a={0},b={0};
    assert(load(&a,1,20261130,3600)==0);
    a.seconds=2700;
    assert(warn_if_needed(&a)==1 && toasts==1);
    assert(warn_if_needed(&a)==0);
    assert(load(&b,1,20261130,3600)==0 && b.seconds==2700 && b.mask==1);
    b.seconds=3600;
    assert(warn_if_needed(&b)==1 && toasts==2 && b.mask==15);
    assert(warn_if_needed(&b)==0);
    assert(load(&a,1,20261201,3600)==0 && a.seconds==0 && a.mask==0);
    assert(load(&a,2,20261130,3600)==0 && a.seconds==0);
    assert(load(&a,1,20261130,7200)==0 && a.seconds==3600 && a.mask==0);
    char title[64]; assert(is_game(1,title)==1 && is_game(0,title)==0);
    assert(update_schedule("00000002 30 30 30 30 30 45 45")==0);
    assert(limit_for(1,0)==3600 && limit_for(2,5)==2700);
    assert(update_schedule("00000002 30 30 30 30 30 45 1441")==-2);
    assert(limit_for(2,6)==2700);
    struct tm november={.tm_year=126,.tm_mon=10,.tm_mday=30,.tm_hour=12,.tm_isdst=-1};
    time_t monday=mktime(&november);
    assert(monday!=(time_t)-1);
    web_publish(1,20261130,0,1,"PPSA12345","Игра \"Демо\"",1,3905,1);
    assert(extend_time("1 20261130 15",monday)==NULL);
    assert(read_extension(1,20261130)==1205 && limit_for(1,0)==3600);
    assert(read_extension(1,20261201)==0 && read_extension(2,20261130)==0);
    assert(extend_time("1 20261201 15",monday)!=NULL);
    assert(extend_time("1 20261130 -1",monday)!=NULL);
    assert(extend_time("1 20261130 1440",monday)!=NULL);
    assert(extend_time("3 20261130 15",monday)!=NULL);
    assert(read_extension(1,20261130)==1205);
    assert(load(&a,1,20261130,4805)==0 && a.seconds==3600 && a.mask==0);
    a.seconds=4805;
    assert(warn_if_needed(&a)==1 && toasts==3);
    a.limit=MAX_EFFECTIVE_LIMIT;
    assert(save(&a)==0 && load(&b,1,20261130,MAX_EFFECTIVE_LIMIT)==0 && b.limit==MAX_EFFECTIVE_LIMIT);
    char *json=malloc(128*1024); assert(json);
    assert(make_status(json,128*1024)==0 && strstr(json,"\"seconds\":3905") &&
           strstr(json,"\"limitSeconds\":4805,\"extensionSeconds\":1205") &&
           strstr(json,"\"gameName\":\"Игра \\\"Демо\\\"\"") && strstr(json,"\"name\":\"Мария\""));
    free(json);

    const char *test_key="0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    assert(atomic_write(DATA_DIR "/web-token.txt",test_key)==0);
    assert(init_key()==0 && !web_key[0]);
    check_http("GET / HTTP/1.1\r\nHost: localhost\r\n\r\n","PS5 Playtime Control");
    check_http("GET /api/status HTTP/1.1\r\nHost: localhost\r\n\r\n","\"seconds\":3905");
    check_http("GET /api/status HTTP/1.1\r\nHost: external.example\r\n\r\n","403 Forbidden");

    const char *body="00000002 20 20 20 20 20 20 20";
    const char *write_header="X-Playtime-Request: 1\r\n";
    post_request("/api/limits","",body,"403 Forbidden");
    post_request("/api/limits",write_header,body,"200 OK");
    assert(limit_for(2,0)==1200 && limit_for(1,0)==3600);

    int weekday=0, today=calendar_day(time(NULL),&weekday);
    assert(today && weekday>=0 && weekday<=6);
    char extension_body[64];
    snprintf(extension_body,sizeof extension_body,"00000002 %08d 15",today);
    post_request("/api/extend",write_header,extension_body,"200 OK");
    post_request("/api/extend",write_header,extension_body,"200 OK");
    assert(read_extension(2,today)==1800 && limit_for(2,weekday)==1200);
    post_request("/api/extend",write_header,"00000002 20010101 15","409 Conflict");
    post_request("/api/extend",write_header,"00000002 20261130 0","400 Bad Request");

    assert(atomic_write(DATA_DIR "/web-key.txt","invalid\n")==0 && init_key()==-1);
    assert(atomic_write(DATA_DIR "/web-key.txt",test_key)==0 && init_key()==0 && key_valid(test_key));
    assert(!key_valid("invalid"));
    check_http("GET /api/status HTTP/1.1\r\nHost: localhost\r\n\r\n","401 Unauthorized");
    post_request("/api/extend",write_header,extension_body,"401 Unauthorized");
    char req[512];
    snprintf(req,sizeof req,"GET /api/status HTTP/1.1\r\nX-Playtime-Key: %s\r\n\r\n",web_key);
    check_http(req,"\"seconds\":3905");
    snprintf(req,sizeof req,"X-Playtime-Key: %s\r\n",test_key);
    post_request("/api/extend",req,extension_body,"200 OK");
    assert(read_extension(2,today)==2700);
    check_http("POST /api/limits HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n","400 Bad Request");
    check_web_recovery();
    puts("Host tests passed"); return 0;
}
