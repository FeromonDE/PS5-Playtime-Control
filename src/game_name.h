#ifndef PLAYTIME_GAME_NAME_H
#define PLAYTIME_GAME_NAME_H

#include <ctype.h>

#define GAME_NAME_SIZE 256
#define METADATA_MAX (128 * 1024)
#ifndef METADATA_ROOT
#define METADATA_ROOT ""
#endif

static const char *json_space(const char *p) {
    while(isspace((unsigned char)*p)) p++;
    return p;
}

static const char *json_after_string(const char *p) {
    if(*p++!='"') return NULL;
    for(;*p;p++) {
        if(*p=='"') return p+1;
        if(*p=='\\'&&!*++p) break;
    }
    return NULL;
}

/* Skip a value to find the next property in a metadata object. */
static const char *json_after_value(const char *p) {
    if(*p=='"') return json_after_string(p);
    if(*p!='{'&&*p!='[') {
        size_t length=strcspn(p,",}] \t\r\n");
        return length?p+length:NULL;
    }
    unsigned depth=1;
    for(p++;*p;p++) {
        if(*p=='"') {
            p=json_after_string(p);
            if(!p) return NULL;
            p--;
        } else if(*p=='{'||*p=='[') {
            depth++;
        } else if((*p=='}'||*p==']')&&!--depth) {
            return p+1;
        }
    }
    return NULL;
}

static const char *json_field(const char *object,const char *key) {
    if(!object||*object!='{') return NULL;
    size_t len=strlen(key);
    const char *p=json_space(object+1);
    while(*p=='"') {
        const char *end=json_after_string(p);
        if(!end) return NULL;
        const char *colon=json_space(end);
        if(*colon!=':') return NULL;
        const char *value=json_space(colon+1);
        if((size_t)(end-p)==len+2&&!memcmp(p+1,key,len)) return value;
        const char *next=json_after_value(value);
        if(!next) break;
        p=json_space(next);
        if(*p!=',') break;
        p=json_space(p+1);
    }
    return NULL;
}

static int json_hex4(const char *p,uint32_t *value) {
    *value=0;
    for(int i=0;i<4;i++) {
        int c=tolower((unsigned char)p[i]);
        if(c>='0'&&c<='9') c-='0';
        else if(c>='a'&&c<='f') c=c-'a'+10;
        else return 0;
        *value=(*value<<4)|(unsigned)c;
    }
    return 1;
}

static int json_metadata_string(const char *p,char *out,size_t cap) {
    if(!p||*p++!='"') return 0;
    size_t used=0;
    while(*p&&*p!='"') {
        uint32_t c=(unsigned char)*p++;
        char bytes[4]={(char)c};
        size_t n=1;
        if(c<32) return 0;
        if(c=='\\') {
            char escape=*p++;
            switch(escape) {
            case '"': case '\\': case '/': bytes[0]=escape; break;
            case 'b': case 'f': case 'n': case 'r': case 't': bytes[0]=' '; break;
            case 'u': {
                if(!json_hex4(p,&c)) return 0;
                p+=4;
                if(c>=0xd800&&c<=0xdbff) {
                    uint32_t low;
                    if(p[0]!='\\'||p[1]!='u'||!json_hex4(p+2,&low)||low<0xdc00||low>0xdfff)
                        return 0;
                    c=0x10000+((c-0xd800)<<10)+(low-0xdc00);
                    p+=6;
                } else if(c>=0xdc00&&c<=0xdfff) return 0;
                if(c<0x80) bytes[0]=c<32?' ':(char)c;
                else if(c<0x800) {
                    n=2;
                    bytes[0]=(char)(0xc0|(c>>6));
                    bytes[1]=(char)(0x80|(c&0x3f));
                } else {
                    n=c<0x10000?3:4;
                    bytes[0]=(char)((n==3?0xe0:0xf0)|(c>>(6*(n-1))));
                    for(size_t i=1;i<n;i++) bytes[i]=(char)(0x80|((c>>(6*(n-1-i)))&0x3f));
                }
                break;
            }
            default: return 0;
            }
        }
        if(n>=cap-used) return 0;
        memcpy(out+used,bytes,n);
        used+=n;
    }
    if(*p!='"'||!used) return 0;
    out[used]=0;
    return strspn(out," ")<used;
}

static int ps5_game_name(const char *json,char *name) {
    const char *languages=json_field(json_space(json),"localizedParameters");
    char default_language[16]={0};
    int has_default=json_metadata_string(json_field(languages,"defaultLanguage"),
                                         default_language,sizeof default_language);
    const char *preferred[]={"ru-RU",has_default?default_language:"","en-US"};
    for(size_t i=0;i<sizeof preferred/sizeof *preferred;i++) {
        if(!*preferred[i]) continue;
        const char *localized=json_field(languages,preferred[i]);
        if(json_metadata_string(json_field(localized,"titleName"),name,GAME_NAME_SIZE)) return 1;
    }
    return json_metadata_string(json_field(json_space(json),"titleName"),name,GAME_NAME_SIZE);
}

static uint16_t metadata_u16(const unsigned char *p) {
    return (uint16_t)((unsigned)p[0]|(unsigned)p[1]<<8);
}

static uint32_t metadata_u32(const unsigned char *p) {
    return (uint32_t)metadata_u16(p)|(uint32_t)metadata_u16(p+2)<<16;
}

static int ps4_game_name(const unsigned char *sfo,size_t size,char *name) {
    if(size<20||memcmp(sfo,"\0PSF",4)) return 0;
    size_t keys=metadata_u32(sfo+8),values=metadata_u32(sfo+12),count=metadata_u32(sfo+16);
    if(values>size||keys>values||keys<20||count>(keys-20)/16) return 0;

    const char *default_name=NULL;
    for(size_t i=0;i<count;i++) {
        const unsigned char *entry=sfo+20+16*i;
        size_t key=metadata_u16(entry),offset=metadata_u32(entry+12),length=metadata_u32(entry+4);
        if(key>=values-keys||offset>size-values||length>size-values-offset||metadata_u16(entry+2)!=0x0204)
            continue;
        const char *label=(const char *)sfo+keys+key;
        if(!memchr(label,0,values-keys-key)) continue;
        const char *value=(const char *)sfo+values+offset;
        const char *end=memchr(value,0,length);
        if(!end||end==value||(size_t)(end-value)>=GAME_NAME_SIZE) continue;
        if(!strcmp(label,"TITLE_08")) {
            snprintf(name,GAME_NAME_SIZE,"%s",value);
            return 1;
        }
        if(!strcmp(label,"TITLE")) default_name=value;
    }
    if(!default_name) return 0;
    snprintf(name,GAME_NAME_SIZE,"%s",default_name);
    return 1;
}

static void read_game_name(const char *id,char *name) {
    static const char *locations[]={
        METADATA_ROOT "/user/appmeta/%s/param.%s",
        METADATA_ROOT "/system_data/priv/appmeta/%s/param.%s",
        METADATA_ROOT "/system_data/priv/appmeta/external/%s/param.%s",
        METADATA_ROOT "/user/app/%s/sce_sys/param.%s",
        METADATA_ROOT "/mnt/ext0/user/app/%s/sce_sys/param.%s"
    };
    char path[256];
    name[0]=0;
    /* The monitor supplies a validated PPSA or CUSA title ID. */
    int ps4=!strncmp(id,"CUSA",4);
    unsigned char *buf=malloc(METADATA_MAX+1);
    if(!buf) return;
    for(size_t i=0;i<sizeof locations/sizeof *locations;i++) {
        snprintf(path,sizeof path,locations[i],id,ps4?"sfo":"json");
        FILE *f=fopen(path,"rb");
        if(!f) continue;
        size_t size=fread(buf,1,METADATA_MAX+1,f);
        int ok=size<=METADATA_MAX&&!ferror(f);
        fclose(f);
        if(!ok) continue;
        buf[size]=0;
        int found=ps4?ps4_game_name(buf,size,name):ps5_game_name((const char *)buf,name);
        if(found&&strcmp(id,name)) {
            free(buf);
            return;
        }
    }
    name[0]=0;
    free(buf);
}

#endif
