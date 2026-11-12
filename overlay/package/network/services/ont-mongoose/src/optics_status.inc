/* Cached kernel status only. Missing, malformed and expired channels stay null.
 * Register access is owned by the kernel's single optical worker. */
struct optics_runtime {
  int running,error,cold,post,pending,mask;
  double temperature,vcc,bias,tx,rx,tx_cdbm,rx_cdbm;
  double age[5];
};
static int optics_number(struct mg_str json,const char *path,double low,double high,double *out){
  double v;
  if(!mg_json_get_num(json,path,&v)||!(v>=low&&v<=high)||v!=(double)(long long)v)return -1;
  *out=v;return 0;
}
static int optics_runtime_read(struct optics_runtime *out){
  char text[1536];double v;struct optics_runtime r={0};
  if(read_status(ONT_ROOT "/proc/hg1_optics",text,sizeof text))return -1;
  struct mg_str j=mg_str(text);
  if(optics_number(j,"$.schema",1,1,&v))return -1;
  if(optics_number(j,"$.running",0,1,&v))return -1;r.running=(int)v;
  if(optics_number(j,"$.error",-4095,0,&v))return -1;r.error=(int)v;
  if(optics_number(j,"$.cold_configured",0,1,&v))return -1;r.cold=(int)v;
  if(optics_number(j,"$.post_cold_configured",0,1,&v))return -1;r.post=(int)v;
  if(optics_number(j,"$.fsu_pending",0,1,&v))return -1;r.pending=(int)v;
  if(optics_number(j,"$.valid_channels",0,31,&v))return -1;r.mask=(int)v;
  if(optics_number(j,"$.temperature_q8",-32768,32767,&r.temperature)||
     optics_number(j,"$.vcc_100uv",0,65535,&r.vcc)||optics_number(j,"$.bias_2ua",0,65535,&r.bias)||
     optics_number(j,"$.tx_power_01uw",0,4294967295.0,&r.tx)||optics_number(j,"$.rx_power_01uw",0,4294967295.0,&r.rx)||
     optics_number(j,"$.tx_cdbm",-32768,32767,&r.tx_cdbm)||optics_number(j,"$.rx_cdbm",-32768,32767,&r.rx_cdbm))return -1;
  if(!r.running||r.error||!r.cold||!r.post)r.mask=0;
  for(unsigned i=0;i<5;i++){
    char path[32];snprintf(path,sizeof path,"$.age_ms[%u]",i);
    r.age[i]=-1;
    if((r.mask&(1u<<i))&&optics_number(j,path,0,15000,&r.age[i]))r.mask&=~(1u<<i);
  }
  *out=r;return 0;
}
static int optical_json(char *out,size_t n){
  struct optics_runtime r={0};int known=!optics_runtime_read(&r);
  char temp[32]="null",volt[32]="null",bias[32]="null",tx[32]="null",rx[32]="null";
  if(known){
    if(r.mask&1)snprintf(temp,sizeof temp,"%.3f",r.temperature/256.0);
    if(r.mask&2)snprintf(volt,sizeof volt,"%.4f",r.vcc/10000.0);
    if(r.mask&4)snprintf(bias,sizeof bias,"%.3f",r.bias/500.0);
    if((r.mask&8)&&r.tx>0)snprintf(tx,sizeof tx,"%.2f",r.tx_cdbm/100.0);
    if((r.mask&16)&&r.rx>0)snprintf(rx,sizeof rx,"%.2f",r.rx_cdbm/100.0);
  }
  mg_snprintf(out,n,"{\"rx_dbm\":%s,\"tx_dbm\":%s,\"temp_c\":%s,\"volt\":%s,\"bias_ma\":%s,\"vendor\":null,\"available\":%s,\"valid_channels\":%d,\"max_age_ms\":15000,\"reason\":%m}",
    rx,tx,temp,volt,bias,known&&r.mask?"true":"false",known?r.mask:0,
    MG_ESC(!known?"runtime-unavailable":r.error?"optical-fault":!r.running?"not-started":r.mask?"cached-measurements":"measurements-pending"));
  return 0;
}
