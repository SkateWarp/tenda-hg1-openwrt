/* Read-only, non-secret handoff from the HG1 provisioner. Schema 1 is deliberately
 * flat and bounded: reject duplicate/unknown keys, escapes and trailing data.
 * Only fixed vocabulary is rendered; no calibration values or credentials. */
struct calibration {int valid,staged;char stage[24],reason[32];};
static void calibration_ws(const char **p){while(**p==' '||**p=='\t'||**p=='\n'||**p=='\r')(*p)++;}
static int calibration_word(const char **p,char *out,size_t cap){
  size_t n=0;calibration_ws(p);if(*(*p)++!='"')return -1;
  while(**p&&**p!='"'){
    unsigned char c=(unsigned char)**p;
    if(n+1>=cap||(!isalnum(c)&&c!='_'&&c!='-'))return -1;
    out[n++]=*(*p)++;
  }
  if(**p!='"')return -1;
  (*p)++;out[n]=0;return 0;
}
static int calibration_bool(const char **p,int *v){
  calibration_ws(p);
  if(!strncmp(*p,"true",4)){*v=1;*p+=4;return 0;}
  if(!strncmp(*p,"false",5)){*v=0;*p+=5;return 0;}
  return -1;
}
static int calibration_parse(const char *p,struct calibration *c){
  static const char *const keys[]={"schema","adapter","plan_valid","digital_profile_staged","stage","reason"};
  unsigned seen=0;calibration_ws(&p);if(*p++!='{')return -1;
  for(;;){
    char key[32],value[32];unsigned k;
    if(calibration_word(&p,key,sizeof key))return -1;
    for(k=0;k<6;k++)if(!strcmp(key,keys[k]))break;
    if(k==6||(seen&(1u<<k)))return -1;
    seen|=1u<<k;
    calibration_ws(&p);if(*p++!=':')return -1;calibration_ws(&p);
    if(k==0){if(*p++!='1')return -1;}
    else if(k==2||k==3){if(calibration_bool(&p,k==2?&c->valid:&c->staged))return -1;}
    else{
      if(calibration_word(&p,value,sizeof value))return -1;
      if(k==1&&strcmp(value,"rtl8290b-hg1-v1"))return -1;
      if(k==4){if(strlen(value)>=sizeof c->stage)return -1;strcpy(c->stage,value);}
      if(k==5)strcpy(c->reason,value);
    }
    calibration_ws(&p);if(*p=='}'){p++;break;}
    if(*p++!=',')return -1;
  }
  calibration_ws(&p);if(*p||seen!=63)return -1;
  if(!strcmp(c->stage,"missing")||!strcmp(c->stage,"invalid")){
    if(c->valid||c->staged)return -1;
  }else if(!strcmp(c->stage,"plan-ready")||!strcmp(c->stage,"driver-rejected")){
    if(!c->valid||c->staged)return -1;
  }else if(!strcmp(c->stage,"staged")){
    if(!c->valid||!c->staged)return -1;
  }else return -1;
  static const char *const reasons[]={"not-run","factory-unavailable","invalid-plan",
    "unsupported-profile","plan-valid","driver-not-ready","driver-rejected",
    "staged-guarded","invalid-identity","internal-error",NULL};
  for(unsigned i=0;reasons[i];i++)if(!strcmp(c->reason,reasons[i]))return 0;
  return -1;
}
static int calibration_guard(const char *name){
  char path[160],buf[16];
  snprintf(path,sizeof path,ONT_ROOT "/sys/module/luna_gpon/parameters/%s",name);
  if(read_status(path,buf,sizeof buf))return -1;
  size_t n=strlen(buf);while(n&&(buf[n-1]=='\n'||buf[n-1]=='\r'))buf[--n]=0;
  if(!strcmp(buf,"Y")||!strcmp(buf,"1"))return 1;
  if(!strcmp(buf,"N")||!strcmp(buf,"0"))return 0;
  return -1;
}
static const char *calibration_bool_json(int v){return v<0?"null":v?"true":"false";}
static int calibration_json(char *out,size_t n){
  char report[1024],state[16]="null",error[16]="null";struct calibration c={0};
  struct health h;int health_known=!get_health(&h);
  struct optics_runtime runtime={0};int runtime_known=!optics_runtime_read(&runtime);
  int available=!read_status(ONT_ROOT "/var/run/hg1-optics-status.json",report,sizeof report);
  int missing=!available&&errno==ENOENT;
  int valid=available&&!calibration_parse(report,&c);
  const char *stage=valid?c.stage:missing?"unavailable":"invalid-report";
  const char *reason=valid?c.reason:missing?"not-run":"invalid-status";
  int hold=calibration_guard("gpon_hold"),off=calibration_guard("laser_off"),skip=calibration_guard("skip_bosa");
  int guarded=hold<0||off<0||skip<0?-1:hold&&off&&skip;
  if(health_known){
    snprintf(error,sizeof error,"%d",h.error);
    if(h.ready&&h.state>=1&&h.state<=7)snprintf(state,sizeof state,"%d",h.state);
  }
  mg_snprintf(out,n,"{\"schema\":1,\"adapter\":\"rtl8290b-hg1-v1\","
    "\"summary_available\":%s,\"plan_valid\":%s,\"digital_profile_staged\":%s,\"stage\":%m,\"reason\":%m,"
    "\"hardware_qualified\":false,\"optical_calibration_applied\":%s,\"activation_supported\":true,"
    "\"activation_blocker\":%m,"
    "\"gpon_hold\":%s,\"laser_off\":%s,\"skip_bosa\":%s,\"guards_requested\":%s,"
    "\"driver_ready\":%s,\"activation_ready\":%s,\"init_error\":%s,\"state_raw\":%s,\"los\":%s,\"ddm_available\":%s}",
    valid?"true":"false",calibration_bool_json(valid?c.valid:-1),calibration_bool_json(valid?c.staged:-1),
    MG_ESC(stage),MG_ESC(reason),
    calibration_bool_json(runtime_known?runtime.cold&&runtime.post&&!runtime.error:-1),
    MG_ESC(!runtime_known?"runtime-unavailable":runtime.error?"optical-fault":runtime.running?"none":"not-started"),
    calibration_bool_json(hold),calibration_bool_json(off),calibration_bool_json(skip),
    calibration_bool_json(guarded),calibration_bool_json(health_known?h.ready:-1),
    calibration_bool_json(health_known?h.activation:-1),error,state,calibration_bool_json(health_known?h.los:-1),calibration_bool_json(runtime_known?runtime.mask!=0:-1));
  return 0;
}
