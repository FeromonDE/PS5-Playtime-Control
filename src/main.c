#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <signal.h>
#include <errno.h>
#ifdef __PROSPERO__
#include <sys/syscall.h>
#endif

#ifndef DATA_DIR
#define DATA_DIR "/data/ps5-playtime-control"
#endif
#define PERIOD 2
#define CHECKPOINT 30
#define MAX_DAILY_MINUTES 1440
#define MAX_EXTRA_SECONDS (MAX_DAILY_MINUTES * 60)
#define MAX_EFFECTIVE_LIMIT (2 * MAX_EXTRA_SECONDS)
extern int sceUserServiceInitialize(void *);
extern int sceUserServiceGetForegroundUser(uint32_t *);
extern int sceSystemServiceGetAppIdOfRunningBigApp(void);
extern int sceLncUtilGetAppTitleId(int, char *);
extern int sceKernelSendNotificationRequest(int, void *, size_t, int);

typedef struct { unsigned char header[45]; char message[3075]; } notification;
typedef struct { uint32_t user; int day; unsigned seconds, mask; int limit; } counter;
static volatile sig_atomic_t stop;
static void on_signal(int sig) { (void)sig; stop=1; }
static int toast(const char *msg) {
    notification n={0};
    snprintf(n.message,sizeof n.message,"%s",msg);
    return sceKernelSendNotificationRequest(0,&n,sizeof n,0);
}
static int atomic_write(const char *path,const char *body) {
    char tmp[256];
    if (snprintf(tmp,sizeof tmp,"%s.tmp",path)>=(int)sizeof tmp) return -1;
    FILE *f=fopen(tmp,"w");
    if(!f) return -1;
    int ok=fputs(body,f)>=0 && fflush(f)==0 && fsync(fileno(f))==0;
    if(fclose(f)!=0) ok=0;
    if(ok && rename(tmp,path)==0) return 0;
    unlink(tmp); return -1;
}
static void state_path(char *out,size_t len,uint32_t u,int d) {
    snprintf(out,len,DATA_DIR "/%08x-%08d.state",(unsigned)u,d);
}
static int save(const counter *s) {
    char path[160],body[128];
    state_path(path,sizeof path,s->user,s->day);
    snprintf(body,sizeof body,"1 %u %u %d\n",s->seconds,s->mask,s->limit);
    return atomic_write(path,body);
}
static int load(counter *s,uint32_t u,int day,int limit) {
    *s=(counter){.user=u,.day=day,.limit=limit};
    char path[160]; state_path(path,sizeof path,u,day);
    FILE *f=fopen(path,"r");
    if(!f) return errno==ENOENT?0:-1;
    unsigned v,secs,mask; int oldlimit;
    int n=fscanf(f,"%u %u %u %d",&v,&secs,&mask,&oldlimit);
    fclose(f);
    if(n!=4||v!=1||secs>172800||mask>15||oldlimit<0||oldlimit>MAX_EFFECTIVE_LIMIT) return -1;
    s->seconds=secs; s->mask=oldlimit==limit?mask:0;
    return 0;
}
static int limit_for(uint32_t user,int weekday) {
    FILE *f=fopen(DATA_DIR "/limits.txt","r");
    if(!f) return -1;
    char line[256]; int result=-1;
    while(fgets(line,sizeof line,f)) {
        unsigned id; int m[7]; char extra;
        int n=sscanf(line,"%x %d %d %d %d %d %d %d %c",&id,
                     &m[0],&m[1],&m[2],&m[3],&m[4],&m[5],&m[6],&extra);
        if(n!=8||id!=user) continue;
        int valid=1;
        for(int i=0;i<7;i++) if(m[i]<-1||m[i]>MAX_DAILY_MINUTES) valid=0;
        if(valid) result=m[weekday]<0?-1:m[weekday]*60;
    }
    fclose(f); return result;
}
static void extension_path(char *out,size_t len,uint32_t user,int day) {
    snprintf(out,len,DATA_DIR "/%08x-%08d.extension",(unsigned)user,day);
}
static int read_extension(uint32_t user,int day) {
    char path[160];
    extension_path(path,sizeof path,user,day);
    FILE *f=fopen(path,"r");
    if(!f) return errno==ENOENT?0:-1;
    unsigned seconds;
    char extra;
    int n=fscanf(f,"%6u %c",&seconds,&extra);
    int failed=ferror(f);
    fclose(f);
    return !failed&&n==1&&seconds<=MAX_EXTRA_SECONDS?(int)seconds:-1;
}
static void configure_tz(void) {
    FILE *f=fopen(DATA_DIR "/timezone.txt","r");
    char buf[128];
    if(f) {
        if(fgets(buf,sizeof buf,f)) {
            buf[strcspn(buf,"\r\n")]=0;
            if(buf[0]) setenv("TZ",buf,1);
        }
        fclose(f);
    }
    tzset();
}
static int calendar_day(time_t wall,int *weekday) {
    struct tm t;
    if(wall==(time_t)-1||!localtime_r(&wall,&t)||t.tm_year<120) return 0;
    *weekday=(t.tm_wday+6)%7;
    return (t.tm_year+1900)*10000+(t.tm_mon+1)*100+t.tm_mday;
}
static int is_game(int app,char *title) {
    if(app<=0) return 0;
    memset(title,0,64);
    if(sceLncUtilGetAppTitleId(app,title)!=0) return 0;
    title[63]=0;
    if(strlen(title)!=9 || (strncmp(title,"PPSA",4)&&strncmp(title,"CUSA",4))) return 0;
    for(int i=4;i<9;i++) if(title[i]<'0'||title[i]>'9') return 0;
    return 1;
}
static int warn_if_needed(counter *s) {
    static const int remain[]={900,300,60,0};
    static const char *msg[]={
        "Осталось 15 минут игрового времени.",
        "Осталось 5 минут игрового времени.",
        "Осталась 1 минута игрового времени.",
        "Игровое время на сегодня закончилось."
    };
    int left=s->limit-(int)s->seconds;
    for(int i=3;i>=0;i--) {
        unsigned bit=1u<<i;
        if(left<=remain[i]) {
            if(s->mask&bit) return 0;
            unsigned old=s->mask;
            s->mask|=(bit<<1)-1;
            if(save(s)!=0) { s->mask=old; return -1; }
            if(toast(msg[i])!=0) { s->mask=old; save(s); return -1; }
            return 1;
        }
    }
    return 0;
}
#include "game_name.h"
#include "web.h"

int main(void) {
    if(mkdir(DATA_DIR,0700)!=0 && errno!=EEXIST) return 1;
    int lock=open(DATA_DIR "/lock",O_CREAT|O_RDWR,0600);
    if(lock<0||flock(lock,LOCK_EX|LOCK_NB)!=0) return 1;
#ifdef __PROSPERO__
    if(syscall(SYS_thr_set_name,-1,"PS5Playtime.elf")==-1) perror("set process name");
#endif
    signal(SIGINT,on_signal); signal(SIGTERM,on_signal); signal(SIGPIPE,SIG_IGN);
    umask(0077);
    configure_tz();
    int init=sceUserServiceInitialize(NULL);
    printf("PS5 Playtime Control 0.3.2, user service init=%08x\n",(unsigned)init);
    if(web_start()!=0) fprintf(stderr,"Web interface unavailable; continuing monitor\n");
    counter s={0}; int active=0, last_app=0, dirty=0;
    time_t last_scan=0;
    char last_title_id[64]={0},game_name[GAME_NAME_SIZE]={0};
    uint32_t last_user=0;
    struct timespec prev={0}; time_t prevwall=0;
    while(!stop) {
        struct timespec now;
        if(clock_gettime(CLOCK_MONOTONIC,&now)!=0) {
            prevwall=0;
            sleep(PERIOD);
            continue;
        }
        time_t wall=time(NULL);
        int weekday=0;
        int day=calendar_day(wall,&weekday);
        uint32_t user=0;
        int user_rc=sceUserServiceGetForegroundUser(&user);
        int app=sceSystemServiceGetAppIdOfRunningBigApp();
        char title_id[64]={0};
        int game=user_rc==0&&user!=0&&user!=UINT32_MAX&&is_game(app,title_id);
        int limit=(day&&user_rc==0)?limit_for(user,weekday):-1;
        if(limit>=0) {
            int extension=read_extension(user,day);
            if(extension>0) limit+=extension;
        }
        char status[256];
        if(user!=last_user||app!=last_app||!prevwall) {
            snprintf(status,sizeof status,"user=%08x user_rc=%08x app=%d title=%s day=%d\n",
                     (unsigned)user,(unsigned)user_rc,app,title_id,day);
            printf("%s",status); atomic_write(DATA_DIR "/status.txt",status);
        }
        double delta=(double)(now.tv_sec-prev.tv_sec)+(now.tv_nsec-prev.tv_nsec)/1e9;
        double wd=difftime(wall,prevwall);
        int tracking=game&&limit>=0;
        int current=active&&tracking&&s.user==user&&s.day==day;
        if(current&&last_user==user&&last_app==app&&prevwall>0&&
           delta>=0&&delta<=PERIOD+3&&wd>=0&&wd<=PERIOD+3) {
            unsigned inc=(unsigned)(delta+0.5);
            if(s.seconds+inc<=172800) { s.seconds+=inc; dirty+=(int)inc; }
        }
        if(active&&!current) {
            if(save(&s)==0) { active=0; dirty=0; }
            else perror("save state");
        }
        if(!active&&tracking) {
            if(load(&s,user,day,limit)==0) { active=1; current=1; }
            else fprintf(stderr,"Unable to read playtime state; will retry\n");
        }
        if(current) {
            if(last_app!=app && dirty>0) dirty=CHECKPOINT;
            if(s.limit!=limit) { s.limit=limit; s.mask=0; dirty=CHECKPOINT; }
            if(dirty>=CHECKPOINT) {
                if(save(&s)==0) dirty=0;
                else perror("checkpoint");
            }
            if(warn_if_needed(&s)<0) fprintf(stderr,"notification or state write failed\n");
        }
        int scan=!last_scan||user!=last_user||difftime(wall,last_scan)>=30||wall<last_scan;
        if(!game) {
            last_title_id[0]=0;
            game_name[0]=0;
        } else if(strcmp(last_title_id,title_id)||(!game_name[0]&&scan)) {
            read_game_name(title_id,game_name);
            snprintf(last_title_id,sizeof last_title_id,"%s",title_id);
        }
        web_publish(user_rc==0?user:0,day,weekday,game,title_id,game_name,
                    current,current?s.seconds:0,scan);
        if(scan) last_scan=wall;
        last_user=user; last_app=app; prev=now; prevwall=wall;
        sleep(PERIOD);
    }
    if(active && save(&s)!=0) perror("final checkpoint");
    web_shutdown();
    close(lock);
    return 0;
}
