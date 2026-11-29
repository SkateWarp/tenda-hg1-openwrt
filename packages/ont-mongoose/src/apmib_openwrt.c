/* OpenWrt HG1 backend. No SDK libraries, raw MTD, devmem or vendor commands.
 * Unsupported operations fail closed. This is an initial backend, not parity
 * with apmib_rtl.c. Read-only GPON health never consumes hardware PM counters. */
#define _GNU_SOURCE
#include "apmib.h"
#include "mongoose.h"
#include "netvalidate.h"
#include <arpa/inet.h>
#include <crypt.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <mntent.h>
#include <pwd.h>
#include <shadow.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifndef ONT_ROOT
#define ONT_ROOT ""
#endif
#ifndef TELEMETRY_CONF
#define TELEMETRY_CONF ONT_ROOT "/etc/ont/telemetry.conf"
#endif
#ifndef UCI_BIN
#define UCI_BIN "/sbin/uci"
#endif
#ifndef UBUS_BIN
#define UBUS_BIN "/bin/ubus"
#endif
#ifndef HG1_NETWORK_BIN
#define HG1_NETWORK_BIN "/usr/sbin/hg1-network"
#endif
static int caller_admin, dirty_network, dirty_system, dirty_hg1;
static pid_t pending_pid;
static unsigned long pending_conn;
static time_t reload_at;
static int read_text(const char *path, char *out, size_t len) {
  if (!out || len < 2) return -1;
  out[0] = 0;
  FILE *f = fopen(path, "r"); if (!f) return -1;
  size_t n = fread(out, 1, len - 1, f);
  int rc = ferror(f) ? -1 : 0; fclose(f); out[n] = 0;
  while (n && (out[n-1]=='\n' || out[n-1]=='\r')) out[--n]=0;
  return rc;
}
/* argv only, bounded output/deadline. Never interpolate a command into a shell. */
static int capture(char *const argv[], char *out, size_t cap) {
  int fd[2], st = 0; size_t n = 0;
  if (!out || cap < 2 || pipe(fd)) return -1;
  out[0] = 0;
  pid_t pid = fork();
  if (pid < 0) { close(fd[0]); close(fd[1]); return -1; }
  if (pid == 0) {
    close(fd[0]); dup2(fd[1], 1); close(fd[1]);
    int devnull = open("/dev/null", O_WRONLY); if (devnull >= 0) {dup2(devnull,2);close(devnull);}
    execv(argv[0], argv); _exit(127);
  }
  close(fd[1]); fcntl(fd[0], F_SETFL, O_NONBLOCK);
  uint64_t end = mg_millis() + 2000; int done = 0, overflow = 0;
  while (mg_millis() < end) {
    char buf[512]; ssize_t got = read(fd[0], buf, sizeof buf);
    if (got > 0) {
      if ((size_t)got >= cap - n) { overflow = 1; break; }
      memcpy(out+n,buf,(size_t)got);n+=(size_t)got;continue;
    }
    if (got == 0) {
      if (waitpid(pid,&st,WNOHANG)==pid) { done=1; break; }
      struct timeval pause={0,20000}; select(0,NULL,NULL,NULL,&pause);
      continue;
    }
    if (got < 0 && errno != EAGAIN && errno != EINTR) break;
    if (waitpid(pid,&st,WNOHANG)==pid) { done=1; /* drain final pipe data */
      while ((got=read(fd[0],buf,sizeof buf))>0) {
        if ((size_t)got >= cap-n) {overflow=1;break;}
        memcpy(out+n,buf,(size_t)got);n+=(size_t)got;
      } break;
    }
    struct timeval tv={0,20000}; fd_set rf; FD_ZERO(&rf);FD_SET(fd[0],&rf);
    select(fd[0]+1,&rf,NULL,NULL,&tv);
  }
  close(fd[0]);
  if (!done) { kill(pid,SIGKILL); while(waitpid(pid,&st,0)<0 && errno==EINTR){} }
  out[n]=0; while(n && (out[n-1]=='\n'||out[n-1]=='\r')) out[--n]=0;
  return done && !overflow && WIFEXITED(st) && WEXITSTATUS(st)==0 ? 0 : -1;
}
static int uci_get(const char *key,char *out,size_t len) {
  char *av[]={UCI_BIN,"-q","get",(char *)key,NULL};return capture(av,out,len);
}
static int uci_set(const char *key,const char *val) {
  char pair[512],out[128];
  if(snprintf(pair,sizeof pair,"%s=%s",key,val)>=(int)sizeof pair)return -1;
  char *av[]={UCI_BIN,"-q","set",pair,NULL};return capture(av,out,sizeof out);
}
static int uci_commit(const char *pkg) {
  char out[128];char *av[]={UCI_BIN,"-q","commit",(char *)pkg,NULL};return capture(av,out,sizeof out);
}
static int factory_sn(char *out,size_t len) {
  /* provisioner publishes only the public serial; never read or export GPON passwords */
  static char serial[64]; static time_t refreshed;
  if(time(NULL)-refreshed>60) {
    refreshed=time(NULL);
    if(read_text(ONT_ROOT "/sys/module/luna_gpon/parameters/onu_sn",serial,sizeof serial))
      (void)uci_get("gpon.identity.sn",serial,sizeof serial);
  }
  if(serial[0]){snprintf(out,len,"%s",serial);return 1;}
  out[0]=0; return 0;
}
static int safe_token(const char *s,size_t maxlen) {
  if(!s||!*s||strlen(s)>maxlen)return 0;
  for(const unsigned char*p=(const unsigned char*)s;*p;p++)
    if(*p<0x20||*p>0x7e||strchr("\"'`$;|&<>\\",*p))return 0;
  return 1;
}
#include "telemetry_config.inc"

struct keymap {const char *name,*uci;};
static const struct keymap map[]={
  {"hg1.mode","hg1.main.mode"},{"hg1.acceleration","hg1.main.acceleration"},
  {"wan.ipv6","hg1.main.ipv6"},
  {"lan.ip","network.lan.ipaddr"},{"lan.mask","network.lan.netmask"},
  {"lan.gw","network.lan.gateway"},{"system.hostname","system.@system[0].hostname"},
  {"wan.mode","network.wan.proto"},{"wan.username","network.wan.username"},
  {"wan.password","network.wan.password"},{"wan.ip","network.wan.ipaddr"},
  {"wan.enabled","network.wan.auto"},{"wan.mtu","network.wan.mtu"},
  {"wan.mask","network.wan.netmask"},{"wan.gw","network.wan.gateway"},
  {"wan.device","network.wan.device"},{NULL,NULL}};
static const struct keymap *lookup(const char *key) {
  for(int i=0;map[i].name;i++) if(!strcmp(key,map[i].name)) return &map[i];
  return NULL;
}
int ont_cfg_get(const char *key,char *out,size_t n) {
  if(!key||!out||n<2)return -1;
  const char*t=telemetry_conf_key(key);
  if(t){telemetry_conf_get(t,out,n);return 0;}
  if(!strcmp(key,"wan.vlan")){
    char dev[32]; if(uci_get("network.wan.device",dev,sizeof dev))return -1;
    if(!strcmp(dev,"gpon0")){snprintf(out,n,"0");return 0;}
    if(!strncmp(dev,"gpon0.",6)){snprintf(out,n,"%s",dev+6);return 0;}
    return -1;
  }
  if(!strcmp(key,"lan.dhcp")){char v[16];int off=uci_get("dhcp.lan.ignore",v,sizeof v)==0&&!strcmp(v,"1");snprintf(out,n,"%s",off?"off":"on");return 0;}
  const struct keymap *m=lookup(key);return m?uci_get(m->uci,out,n):-1;
}
int ont_cfg_set(const char *key,const char *val) {
  if(!key||!val||strlen(val)>127||strpbrk(val,"\r\n"))return ONT_EINVAL;
  const char*t=telemetry_conf_key(key);if(t)return telemetry_conf_set(t,val);
  if(!strcmp(key,"wan.vlan")){
    if(!*val)return ONT_EINVAL;
    for(const char*p=val;*p;p++)if(!isdigit((unsigned char)*p))return ONT_EINVAL;
    char*end;unsigned long vid=strtoul(val,&end,10);
    if(*end||vid>4094)return ONT_EINVAL;
    char dev[24]; if(vid)snprintf(dev,sizeof dev,"gpon0.%lu",vid);else snprintf(dev,sizeof dev,"gpon0");
    int rc=uci_set("network.wan.device",dev);if(!rc)dirty_network=1;return rc;
  }
  const struct keymap*m=lookup(key);if(!m)return -1;
  if(!strcmp(key,"hg1.mode")){
    if(strcmp(val,"router")&&strcmp(val,"passthrough"))return ONT_EINVAL;
  }else if(!strcmp(key,"hg1.acceleration")){
    if(strcmp(val,"off")&&strcmp(val,"software")&&strcmp(val,"hardware"))return ONT_EINVAL;
  }else if(!strcmp(key,"wan.ipv6")){
    if(strcmp(val,"auto")&&strcmp(val,"0"))return ONT_EINVAL;
  }else if(!strcmp(key,"lan.ip")||!strcmp(key,"wan.ip")||!strcmp(key,"lan.gw")||!strcmp(key,"wan.gw")){
    unsigned char ip[4];if(!ont_parse_ipv4(val,ip)||!ont_ipv4_is_unicast(ip))return ONT_EINVAL;
  }else if(!strcmp(key,"lan.mask")||!strcmp(key,"wan.mask")){
    unsigned char ip[4],prefix;if(!ont_ipv4_mask_prefix(val,0,&prefix,ip))return ONT_EINVAL;
  }else if(!strcmp(key,"system.hostname")){
    if(strlen(val)>63||!ont_valid_hostname(val))return ONT_EINVAL;
  }else if(!strcmp(key,"wan.mode")){
    if(strcmp(val,"dhcp")&&strcmp(val,"static")&&strcmp(val,"pppoe")&&strcmp(val,"none"))return ONT_EINVAL;
  }else if(!strcmp(key,"wan.enabled")){
    if(strcmp(val,"0")&&strcmp(val,"1"))return ONT_EINVAL;
  }else if(!strcmp(key,"wan.mtu")){
    if(!*val)return ONT_EINVAL;
    for(const char*p=val;*p;p++)if(!isdigit((unsigned char)*p))return ONT_EINVAL;
    char*end;unsigned long mtu=strtoul(val,&end,10);
    if(*end||mtu<576||mtu>1492)return ONT_EINVAL;
  }else if(!strcmp(key,"wan.device")){
    if(!*val||strlen(val)>15)return ONT_EINVAL;
    for(const unsigned char*p=(const unsigned char*)val;*p;p++)if(!isalnum(*p)&&*p!='.'&&*p!='_'&&*p!='-')return ONT_EINVAL;
  }
  int rc=uci_set(m->uci,val);
  if(!rc&&!strcmp(key,"wan.mode"))rc=uci_set("network.wan.auto",strcmp(val,"none")?"1":"0");
  if(!rc){if(!strncmp(m->uci,"network.",8))dirty_network=1;else if(!strncmp(m->uci,"hg1.",4))dirty_hg1=1;else dirty_system=1;}return rc;
}
int ont_cfg_commit(void) {
  if(dirty_network && uci_commit("network"))return -1;
  if(dirty_system && uci_commit("system"))return -1;
  if(dirty_hg1 && uci_commit("hg1"))return -1;
  if(dirty_system){char name[64];if(!uci_get("system.@system[0].hostname",name,sizeof name) && sethostname(name,strlen(name)))return -1;}
  if(dirty_network||dirty_system||dirty_hg1)reload_at=time(NULL)+2;
  dirty_network=dirty_system=dirty_hg1=0;return 0;
}
static int network_reload(void) {char *av[]={HG1_NETWORK_BIN,"apply",NULL};return run_argv(av);}
void ont_backend_poll(void) {
  if(pending_pid>0)return;
  if(reload_at && time(NULL)>=reload_at){reload_at=0;pid_t p=fork();if(p==0){_exit(network_reload()?1:0);}else if(p>0)pending_pid=p;}
}
int ont_backend_init(void) { umask(0077); return 0; }
void ont_backend_free(void) {}
int ont_dhcpv4_write(void) { return 0; } /* netifd/dnsmasq own their configuration */
int ont_selftest_dhcpv4(void) {return -1;}
void ont_set_caller_admin(int a){caller_admin=a!=0;}
void ont_async_bind(unsigned long c){pending_conn=c;}
int ont_async_reap(unsigned long*c,int*ok){
  if(pending_pid<=0)return 0;
  int st;pid_t r=waitpid(pending_pid,&st,WNOHANG);if(r<=0)return 0;
  *c=pending_conn;*ok=WIFEXITED(st)&&WEXITSTATUS(st)==0;pending_pid=0;pending_conn=0;return 1;
}
int ont_action(const char*a,const char*j){
  (void)j;if(!a)return -1;
  if(!strcmp(a,"telemetry_start")||!strcmp(a,"telemetry_stop")) {
    if(!caller_admin)return ONT_EPERM;
    return telemetry_conf_set("ENABLED",!strcmp(a,"telemetry_start")?"1":"0");
  }
  if(!strcmp(a,"telemetry_test")){FILE*f=fopen(ONT_TLM_TEST_FILE,"w");if(!f)return -1;return fclose(f)?-1:0;}
  if(!strcmp(a,"wan_apply")||!strcmp(a,"network_apply")){
    if(!caller_admin)return ONT_EPERM;
    if(pending_pid>0)return ONT_EBUSY;
    if(ont_cfg_commit())return -1;
    reload_at=0;
    pending_pid=fork();if(pending_pid<0){pending_pid=0;return -1;}if(pending_pid==0)_exit(network_reload()?1:0);
    return ONT_DEFERRED;
  }
  /* No firmware, identity, bootloader, reset, reboot, register or shell actions
   * are enabled by this compile-only qualification port. */
  return -1;
}
int ont_reboot_pending(void){return 0;}
int ont_onboarding_pending(void){return 0;}
int ont_onboarding_waiting(void){return 0;}
int ont_zrvboot_legacy_active(void){return 1;} /* unknown boot-policy state: deny cloning */
int ont_factory_reset_prepare(void){return -1;}
int ont_ppp_txqlen_reconcile(void){return 0;} /* vendor workaround does not apply */
void ont_status_daemon(void){/* No unsafe full /proc/gpon dump. */}
void ont_status_daemon_ensure(void){}
/* Small status files only. Reject truncation, embedded NUL and special files.
 * O_NONBLOCK avoids a malformed FIFO stalling the HTTP event loop. */
static int read_status(const char *path,char *out,size_t cap) {
  int fd=open(path,O_RDONLY|O_NONBLOCK|O_NOFOLLOW);struct stat st;size_t used=0;
  if(fd<0)return -1;
  if(fstat(fd,&st)||!S_ISREG(st.st_mode)){close(fd);errno=EINVAL;return -1;}
  while(used<cap-1){
    ssize_t n=read(fd,out+used,cap-1-used);
    if(n<0&&errno==EINTR)continue;
    if(n<0){close(fd);return -1;}if(!n)break;used+=(size_t)n;
  }
  char extra;ssize_t n;
  do{n=read(fd,&extra,1);}while(n<0&&errno==EINTR);
  close(fd);if(n!=0||memchr(out,0,used)){errno=EINVAL;return -1;}
  out[used]=0;return 0;
}
struct health {int ready,activation,error,state,los;char optics[32];};
static int get_health(struct health*h){
  char text[1024];struct health parsed={0};unsigned seen=0;
  memset(h,0,sizeof *h);h->los=-1;
  if(read_status(ONT_ROOT "/proc/gpon_health",text,sizeof text))return -1;
  char *save,*line=strtok_r(text,"\n",&save);
  static const char *const keys[]={"driver_ready:","activation_ready:","init_error:","onu_state:","los:"};
  int *const values[]={&parsed.ready,&parsed.activation,&parsed.error,&parsed.state,&parsed.los};
  while(line){
    for(unsigned i=0;i<5;i++)if(!strncmp(line,keys[i],strlen(keys[i]))){
      char *end;errno=0;long v=strtol(line+strlen(keys[i]),&end,10);
      if(errno||end==line+strlen(keys[i])||*end||v<INT_MIN||v>INT_MAX||(seen&(1u<<i)))return -1;
      *values[i]=(int)v;seen|=1u<<i;break;
    }
    if(!strncmp(line,"optics_backend: ",16)){
      const char *v=line+16;
      if(seen&32)return -1;
      if(strcmp(v,"RTL8290B")&&strcmp(v,"GN25L95")&&strcmp(v,"self-managed")&&strcmp(v,"unknown"))return -1;
      snprintf(parsed.optics,sizeof parsed.optics,"%s",v);seen|=32;
    }
    line=strtok_r(NULL,"\n",&save);
  }
  if(seen!=63||parsed.ready<0||parsed.ready>1||parsed.activation<0||parsed.activation>1||
     parsed.state<0||parsed.state>7||parsed.los<-1||parsed.los>1)return -1;
  *h=parsed;return 0;
}
#include "optics_status.inc"
#include "calibration_status.inc"
int ont_pon_state_raw(unsigned int*state){struct health h;if(!state||get_health(&h)||!h.ready||h.state<1||h.state>7)return -1;*state=(unsigned)h.state;return 0;}
static int omci_json(char*out,size_t n){
  struct health h;int known=!get_health(&h),valid=known&&h.ready&&h.state>=1&&h.state<=7;
  char state[8]="O?",raw[16]="null",error[16]="null";if(known)snprintf(error,sizeof error,"%d",h.error);if(valid){snprintf(state,sizeof state,"O%d",h.state);snprintf(raw,sizeof raw,"%d",h.state);}
  mg_snprintf(out,n,"{\"enabled\":%s,\"state\":%m,\"state_raw\":%s,\"los\":%s,\"los_known\":%s,\"onu_id\":null,\"mib_sync\":null,\"reprovision\":\"unsupported\",\"driver_ready\":%s,\"activation_ready\":%s,\"init_error\":%s,\"optics_backend\":%m}",known&&h.ready?"true":"false",MG_ESC(state),raw,known&&h.los>=0?(h.los?"true":"false"):"null",known&&h.los>=0?"true":"false",known?(h.ready?"true":"false"):"null",known?(h.activation?"true":"false"):"null",error,MG_ESC(known?h.optics:"unknown"));return 0;
}
int ont_status_cached(const char*g,char*out,size_t n){
  /* Each implemented source is either a cached kernel value or ordinary
   * proc/netifd metadata. No hardware diagnostic dump is consumed. */
  return ont_status_json(g,out,n);
}
int ont_los_status_json(char*out,size_t n){struct health h;int known=!get_health(&h)&&h.los>=0;char opt[512],state[8]="O?";optical_json(opt,sizeof opt);if(h.ready&&h.state>=1&&h.state<=7)snprintf(state,sizeof state,"O%d",h.state);mg_snprintf(out,n,"{\"los\":%s,\"los_known\":%s,\"state\":%m,\"pon_mode\":\"GPON\",\"optical\":%s}",known?(h.los?"true":"false"):"null",known?"true":"false",MG_ESC(state),opt);return 0;}
static void lan_mac(char*out,size_t n){if(read_text(ONT_ROOT "/sys/class/net/br-lan/address",out,n))read_text(ONT_ROOT "/sys/class/net/eth0/address",out,n);}
static const char *active_bank(void) {
  static const char *const labels[]={"boot","env","env2","config","k0","r0","k1","r1"};
  static const unsigned sizes[]={0x40000,0x2000,0x2000,0x32000,0x140000,0x285000,0x140000,0x285000};
  static const unsigned single_sizes[]={0x40000,0x2000,0x2000,0x32000,0x20a000,0x580000};
  static const unsigned persistent_sizes[]={0x40000,0x2000,0x2000,0x32000,0x20a000,0x480000,0x100000};
  char board[64],line[160],cmdline[1024];
  unsigned valid=0,single=0,persistent=0,expanded=0,seen=0,count=0;
  int bad=0;
  if(read_text(ONT_ROOT "/tmp/sysinfo/board_name",board,sizeof board)||strcmp(board,"tenda,hg1"))return "unknown";
  FILE*f=fopen(ONT_ROOT "/proc/mtd","r");if(!f)return "unknown";
  while(fgets(line,sizeof line,f)){
    unsigned i,size,erase;char label[64];
    if(sscanf(line,"mtd%u: %x %x \"%63[^\"]\"",&i,&size,&erase,label)==4){
      count++;
      if(i>=8){bad=1;continue;}
      if(seen&(1u<<i))bad=1;seen|=1u<<i;
      if(size==sizes[i]&&!strcmp(label,labels[i]))valid|=1u<<i;
      if(i<6&&size==single_sizes[i]&&!strcmp(label,labels[i]))single|=1u<<i;
      if(i<7&&!strcmp(label,i==6?"rootfs_data":labels[i])){
        unsigned expanded_size=i==5?0x3e0000:i==6?0x1a0000:persistent_sizes[i];
        if(size==persistent_sizes[i])persistent|=1u<<i;
        if(size==expanded_size)expanded|=1u<<i;
      }
    }
  }
  fclose(f);
  int is_single=(count==6&&single==63)||(count==7&&(persistent==127||expanded==127));
  if(bad||(!is_single&&(count!=8||valid!=255))||read_text(ONT_ROOT "/proc/cmdline",cmdline,sizeof cmdline))return "unknown";
  char*save,*tok=strtok_r(cmdline," \t",&save);
  while(tok){
    if(!strcmp(tok,"root=31:5")||!strcmp(tok,"root=/dev/mtdblock5"))return is_single?"single":"A";
    if(!is_single&&(!strcmp(tok,"root=31:7")||!strcmp(tok,"root=/dev/mtdblock7")))return "B";
    tok=strtok_r(NULL," \t",&save);
  }
  return "unknown";
}
static int configuration_persistent(void) {
  FILE *file = setmntent(ONT_ROOT "/proc/mounts", "r");
  if (!file) return -1;

  enum { OTHER, FLASH, UPPER } storage, config = OTHER;
  int depth = -1, flash_upper = 0, child_other = 0, child_upper = 0;
  struct mntent *entry;
  while ((entry = getmntent(file)) != NULL) {
    const char *path = entry->mnt_dir;
    int rw = hasmntopt(entry, "rw") != NULL;
    int flash = rw && !strcmp(entry->mnt_fsname, "/dev/mtdblock6") &&
                !strcmp(entry->mnt_type, "jffs2");
    if (!strcmp(path, "/overlay")) flash_upper = flash;

    int rank = !strcmp(path, "/") ? 0 : !strcmp(path, "/etc") ? 1 :
               !strcmp(path, "/etc/config") ? 2 : -1;
    int child = !strncmp(path, "/etc/config/", sizeof("/etc/config/") - 1);
    if (rank < 0 && !child) continue;

    storage = OTHER;
    if (flash) {
      storage = FLASH;
    } else if (rw && !strcmp(entry->mnt_type, "overlay")) {
      char *save, *opt = strtok_r(entry->mnt_opts, ",", &save);
      for (; opt; opt = strtok_r(NULL, ",", &save))
        if (!strcmp(opt, "upperdir=/overlay/upper")) storage = UPPER;
    }
    if (child) {
      child_other |= storage == OTHER;
      child_upper |= storage == UPPER;
    } else if (rank >= depth) {
      config = storage;
      depth = rank;
    }
  }
  int failed = ferror(file);
  endmntent(file);
  if (failed) return -1;
  return !child_other && (!child_upper || flash_upper) &&
         (config == FLASH || (config == UPPER && flash_upper));
}
static int system_json(char*out,size_t n){
  char host[128]="",version[96]="",upstr[64]="",ip[64]="",mask[64]="",mac[32]="",carrier[16]="";
  read_text(ONT_ROOT "/proc/sys/kernel/hostname",host,sizeof host);read_text(ONT_ROOT "/etc/openwrt_version",version,sizeof version);
  read_text(ONT_ROOT "/proc/uptime",upstr,sizeof upstr);ont_cfg_get("lan.ip",ip,sizeof ip);ont_cfg_get("lan.mask",mask,sizeof mask);lan_mac(mac,sizeof mac);
  read_text(ONT_ROOT "/sys/class/net/eth0/carrier",carrier,sizeof carrier);
  const char*bank=active_bank();
  long free_kb=-1;FILE*f=fopen(ONT_ROOT "/proc/meminfo","r");char line[128];long kb;
  if(f){while(fgets(line,sizeof line,f)){if(sscanf(line,"MemAvailable: %ld kB",&kb)==1){free_kb=kb;break;}if(free_kb<0&&sscanf(line,"MemFree: %ld kB",&kb)==1)free_kb=kb;}fclose(f);}
  char free_json[24]="null",uptime_json[24]="null";if(free_kb>=0)snprintf(free_json,sizeof free_json,"%ld",free_kb);if(isdigit((unsigned char)upstr[0]))snprintf(uptime_json,sizeof uptime_json,"%ld",atol(upstr));
  mg_snprintf(out,n,"{\"mode\":\"OpenWrt HG1 experimental\",\"configuration_persistent\":%s,\"model\":%m,\"fw\":%m,\"bank\":%m,\"uptime_s\":%s,\"mem_free_kb\":%s,\"cpu_pct\":null,\"lan_ip\":%m,\"lan_mask\":%m,\"lan_mac\":%m,\"lan_link\":%m,\"dns\":null}",calibration_bool_json(configuration_persistent()),MG_ESC(host),MG_ESC(version),MG_ESC(bank),uptime_json,free_json,MG_ESC(ip),MG_ESC(mask),MG_ESC(mac),MG_ESC(!strcmp(carrier,"1")?"up":!strcmp(carrier,"0")?"down":"unknown"));return 0;
}
int ont_status_json(const char*g,char*out,size_t n){
  if(!g||!out||n<2)return -1;
  if(!strcmp(g,"capabilities")){snprintf(out,n,"{\"backend\":\"openwrt-hg1\",\"experimental\":true,\"firmware_upgrade\":false,\"factory_reset\":false,\"boot_policy\":false,\"identity_write\":false,\"gpon_health\":true,\"calibration_status\":true,\"optical_activation\":true,\"optical_ddm\":true,\"configuration_persistence\":true,\"network_uci\":true,\"telemetry\":true,\"auth\":\"OpenWrt shadow; root/admin aliases\",\"tls\":\"built-in, requires device certificate\"}");return 0;}
  if(!strcmp(g,"gpon_diag")){
    struct health h;int known=!get_health(&h),valid=known&&h.ready&&h.state>=1&&h.state<=7;
    char state[16]="null",los[8]="null";
    if(valid)snprintf(state,sizeof state,"%d",h.state);
    if(known&&h.los>=0)snprintf(los,sizeof los,"%d",!!h.los);
    mg_snprintf(out,n,"{\"sample_ts\":%ld,\"state_raw\":%s,\"alarm_los\":%s,\"onu_id\":null,\"hardware_counters_available\":false}",(long)time(NULL),state,los);return 0;
  }
  if(!strcmp(g,"pon_stats")){
    snprintf(out,n,"{\"bytes_tx\":null,\"bytes_rx\":null,\"packets_tx\":null,\"packets_rx\":null,\"unicast_tx\":null,\"unicast_rx\":null,\"multicast_tx\":null,\"multicast_rx\":null,\"broadcast_tx\":null,\"broadcast_rx\":null,\"available\":false}");return 0;
  }
  if(!strcmp(g,"deviceinfo")){
    char sn[64]="",mac[32]="";factory_sn(sn,sizeof sn);lan_mac(mac,sizeof mac);
    mg_snprintf(out,n,"{\"device_type\":\"OpenWrt\",\"pon_mode_label\":\"GPON\",\"gpon_sn\":%m,\"elan_mac\":%m,\"identity_write\":false}",MG_ESC(sn),MG_ESC(mac));return 0;
  }
  if(!strcmp(g,"calibration"))return calibration_json(out,n);
  if(!strcmp(g,"system"))return system_json(out,n);
  if(!strcmp(g,"omci"))return omci_json(out,n);
  if(!strcmp(g,"optical"))return optical_json(out,n);
  if(!strcmp(g,"epon")){snprintf(out,n,"{\"pon_mode\":\"GPON\",\"epon_supported\":false}");return 0;}
  if(!strcmp(g,"zrvboot")){snprintf(out,n,"{\"supported\":false,\"zrvboot_mode\":\"unknown\",\"zrvboot_status\":\"Not validated by this OpenWrt port\",\"firmware_upgrade\":false}");return 0;}
  if(!strcmp(g,"wan")){char raw[4096];char *av[]={UBUS_BIN,"call","network.interface.wan","status",NULL};if(capture(av,raw,sizeof raw))return -1;struct mg_str j=mg_str(raw);char *proto=mg_json_get_str(j,"$.proto"),*ip=mg_json_get_str(j,"$.ipv4-address[0].address");bool up=false;mg_json_get_bool(j,"$.up",&up);mg_snprintf(out,n,"{\"mode\":%m,\"mode_label\":%m,\"link\":%m,\"ipv4\":%m,\"present\":true,\"vlan_label\":\"netifd\",\"uptime_s\":null}",MG_ESC(proto?proto:"unknown"),MG_ESC(proto?proto:"unknown"),MG_ESC(up?"up":"down"),MG_ESC(ip?ip:""));mg_free(proto);mg_free(ip);return 0;}
  if(!strcmp(g,"telemetry")){struct ont_telemetry_cfg c;ont_telemetry_config(&c);mg_snprintf(out,n,"{\"running\":%s,\"transport\":%m,\"host\":%m,\"port\":%d,\"path\":%m,\"poll\":%d,\"heartbeat\":%d,\"sn\":%m,\"last_push\":\"See delivery status\"}",c.enabled?"true":"false",MG_ESC(c.transport),MG_ESC(c.host),c.port,MG_ESC(c.path),c.poll,c.heartbeat,MG_ESC(c.station_id));return 0;}
  if(!strcmp(g,"web")){int en,port;ont_web_cfg(&en,&port);snprintf(out,n,"{\"enabled\":true,\"port\":%d}",port);return 0;}
  return -1;
}
void ont_vlog(const char*fmt,...){if(access(ONT_ROOT "/tmp/ont_verbose",F_OK))return;va_list ap;va_start(ap,fmt);fprintf(stderr,"ont-mongoose: ");vfprintf(stderr,fmt,ap);fputc('\n',stderr);va_end(ap);}
int ont_auth_check(const char*user,const char*pass){
  if(!user||!pass||!*pass||strlen(pass)>128)return 0;
  const char*account=!strcmp(user,"admin")?"root":!strcmp(user,"user")?"ontuser":user;
  if(strcmp(account,"root")&&strcmp(account,"ontuser"))return 0;
  struct spwd*s=getspnam(account);if(!s||!s->sp_pwdp||!*s->sp_pwdp||s->sp_pwdp[0]=='!'||s->sp_pwdp[0]=='*')return 0;
  char hash[256];snprintf(hash,sizeof hash,"%s",s->sp_pwdp);char*got=crypt(pass,hash);if(!got)return 0;
  size_t a=strlen(got),b=strlen(hash);unsigned diff=(unsigned)(a^b);for(size_t i=0;i<a&&i<b;i++)diff|=(unsigned char)got[i]^(unsigned char)hash[i];return diff==0;
}
const char*ont_auth_role(const char*u){return u&&(!strcmp(u,"admin")||!strcmp(u,"root"))?"admin":"user";}
int dynauth_refresh_passwd(void){return 0;} /* OpenWrt shadow owns credentials */
int ont_set_epoch(long e){(void)e;return -1;} /* managed by sysntpd, not browser */
int ont_set_password(const char*r,const char*o,const char*n,const char*u){(void)r;(void)o;(void)n;(void)u;return -1;}
int ont_web_cfg(int*enabled,int*port){char value[16];*enabled=1;*port=80;if(!uci_get("ont_mongoose.main.port",value,sizeof value)){unsigned long p;if(ont_parse_uint(value,1,65535,&p))*port=(int)p;}return 0;}
int ont_devinfo_json(char*out,size_t n){time_t now=time(NULL);struct tm t;char stamp[40]="",mac[32]="";localtime_r(&now,&t);strftime(stamp,sizeof stamp,"%Y-%m-%dT%H:%M:%S",&t);lan_mac(mac,sizeof mac);mg_snprintf(out,n,"{\"time\":%m,\"mac\":%m}",MG_ESC(stamp),MG_ESC(mac));return 0;}
int ont_config_backup_file(const char*p){(void)p;return -1;}
int ont_config_restore(const char*d,size_t n){(void)d;(void)n;return -1;}
int ont_fw_begin(int f){(void)f;return -1;}
int ont_fw_busy(void){return 0;}
int ont_fw_chunk(const char*d,unsigned long n){(void)d;(void)n;return -1;}
int ont_fw_end(void){return -1;}
int ont_fw_poll(void){return -1;}
int ont_fw_progress(char*out,size_t n){snprintf(out,n,"{\"state\":\"disabled\",\"phase\":\"OpenWrt port is not qualified for flash writes\",\"percent\":0}");return 0;}
void ont_fw_abort(void){}
