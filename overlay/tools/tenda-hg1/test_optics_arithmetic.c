/* SPDX-License-Identifier: GPL-2.0-only */
/* Reproducible host-only arithmetic review; all inputs are synthetic.
 * Run from the OpenWrt repository root:
 * cc -std=c99 -O1 -g -fsanitize=undefined -fno-sanitize-recover=all \
 *   -I package/utils/gpon-provision/src tools/tenda-hg1/test_optics_arithmetic.c \
 *   -o /tmp/hg1-optics-arithmetic
 * /tmp/hg1-optics-arithmetic
 *
 * Include the implementation to use its accepted field limits when generating
 * mostly valid plans, then deliberately violate modes, extents, ADC/code bounds
 * and temperature bounds. This is an arithmetic/UB and failure-output test;
 * it is not an independent oracle for those parser limits or hardware behavior.
 * 25,000 deterministic iterations invoke fourteen APIs each (350,000 calls).
 * Every negative return must preserve the caller's output byte for byte.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hg1_optics.c"
static uint32_t seed=0x8290b, calls, errors;
static uint32_t rnd(void){seed=seed*1664525u+1013904223u;return seed;}
#define RUN(expr, obj) do { unsigned char prev[sizeof(obj)];memset(&(obj),0xa5,sizeof(obj));memcpy(prev,&(obj),sizeof(obj));int rc=(expr);calls++;if(rc<0){errors++;if(memcmp(prev,&(obj),sizeof(obj))){fprintf(stderr,"output modified line %u\n",__LINE__);return 2;}} }while(0)
int main(void){
 uint8_t d[1566];uint16_t temp[14];uint32_t tx[10],rx[60],value;unsigned index;int32_t signed_value;uint8_t apd;
 struct hg1_optics_plan p;struct hg1_optics_codes c;struct hg1_optics_register r;struct hg1_optics_rx_adc adc;
 for(unsigned run=0;run<25000;run++){
  for(unsigned i=0;i<sizeof(d);i++)d[i]=(uint8_t)(rnd()>>24);
  d[512]=133;
  for(unsigned i=0;i<sizeof(limits)/sizeof(*limits);i++)d[1400+limits[i].offset]%=limits[i].exclusive;
  d[1418]&=7;d[1420]&=15;d[1422]&=15;d[1427]&=15;d[1428]&=31;d[1429]&=7;d[1430]&=3;d[1434]&=1;
  d[1528]&=15;d[1529]&=31;d[1530]&=7;d[1531]&=3;d[1533]&=1;
  d[1501]=run%2;d[1440]=1;d[1507]=0;d[1560]=run%3;
  for(unsigned i=0;i<14;i++)temp[i]=(uint16_t)(rnd()%512);
  if(run%19==0)temp[run%14]=512;
  for(unsigned i=0;i<10;i++)tx[i]=rnd();for(unsigned i=0;i<60;i++)rx[i]=rnd();
  unsigned mode=run%4;size_t n=run%23?sizeof(d):run%sizeof(d);
  RUN(hg1_optics_parse(d,n,mode,&p),p);
  RUN(hg1_optics_initial_register(d,n,mode,run%520,&r),r);
  RUN(hg1_optics_temperature_index(temp,&index),index);
  RUN(hg1_optics_apc(d,n,mode,temp,&c),c);
  RUN(hg1_optics_apd(d,n,mode,temp,&apd),apd);
  RUN(hg1_optics_current(run%5000,&value),value);
  RUN(hg1_optics_fsu(d,n,mode,run%3?0x30:0,run%4200,(run*7)%4200,temp,&c),c);
  RUN(hg1_optics_ddm_temperature(d,n,mode,temp,(uint8_t)run,&signed_value),signed_value);
  RUN(hg1_optics_ddm_vcc(rnd()&0xffffff,rnd()&0xffffff,rnd()&0xffffff,&value),value);
  RUN(hg1_optics_vmpd(rnd()&0xffffff,rnd()&0xffffff,rnd()&0xffffff,&value),value);
  RUN(hg1_optics_tx_sample(rnd(),rnd(),run%260,run%4,&value),value);
  RUN(hg1_optics_ddm_tx(d,n,mode,tx,run%260,run%4,&value),value);
  adc=(struct hg1_optics_rx_adc){rnd()&0xffffff,rnd()&0xffffff,rnd()&0xffffff,rnd()&0xffffff,rnd()&0xffffff};
  RUN(hg1_optics_rx_sample(d,n,mode,run%152,&adc,&value),value);
  RUN(hg1_optics_ddm_rx(d,n,mode,rx,&value),value);
 }
 printf("{\"calls\":%u,\"error_outputs_preserved\":%u,\"undefined_behavior_sanitizer\":\"PASS\",\"synthetic_inputs_only\":true}\n",calls,errors);return 0;
}
