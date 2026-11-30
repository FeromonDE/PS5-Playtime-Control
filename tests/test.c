#include <assert.h>
#define DATA_DIR "./test-state"
#define main payload_main
#include "../src/main.c"
#undef main
static int toasts;
int sceUserServiceInitialize(void *p) { (void)p; return 0; }
int sceUserServiceGetUserName(uint32_t u,char *name,size_t n) { (void)u; snprintf(name,n,"Test user"); return 0; }
int sceUserServiceGetForegroundUser(uint32_t *u) { *u=1; return 0; }
int sceSystemServiceGetAppIdOfRunningBigApp(void) { return 1; }
int sceLncUtilGetAppTitleId(int a,char *t) { (void)a; strcpy(t,"PPSA12345"); return 0; }
int sceKernelSendNotificationRequest(int a,void *b,size_t c,int d) {
    (void)a;(void)b;(void)c;(void)d; toasts++; return 0;
}
int main(void) {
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
    web_publish(1,20261130,0,1,"PPSA12345",1,3600,1);
    char *json=malloc(128*1024); assert(json);
    assert(make_status(json,128*1024)==0 && strstr(json,"\"seconds\":3600") && strstr(json,"00000002"));
    free(json);
    assert(init_key()==0 && strlen(web_key)==64 && key_valid(web_key));
    assert(!key_valid("invalid"));
    puts("Host tests passed"); return 0;
}
