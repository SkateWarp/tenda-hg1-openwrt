#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# No arguments. Only the fixed service classes go through a local, private pipe.
set -u
[ "$#" -eq 0 ] || exit 2
export LC_ALL=C
{
    for class in 47 84 130 171 266 268 281 280 262; do
        printf 'BEGIN_CLASS %s\n' "$class"
        omci-mib dump "$class" 2>/dev/null
        printf 'END_CLASS %s %s\n' "$class" "$?"
    done
} | awk '
function fields(c,names,widths,   a,b,i,n) {
    n=split(names,a," "); split(widths,b," ")
    for(i=1;i<=n;i++) if(a[i]!="-") { label[c,i]=a[i]; width[c,i]=b[i]+0 }
}
function hex(s,   i,v) {
    v=0
    for(i=1;i<=length(s);i++) v=16*v+index("0123456789abcdef",substr(s,i,1))-1
    return v
}
function bits(w,lo,size) {return int(w/power[lo])%power[size]}
function token(name,   i) {
    for(i=1;i<=NF;i++) if(index($i,name "=")==1) return substr($i,length(name)+2)
    return ""
}
function uint(s) {return s ~ /^[0-9]+$/ && length(s)<=10 && (s+0)<=4294967295}
function clear_instance(   i) { for(i in values) delete values[i]; instance=-1; filter=""; table=""; overrides="" }
function print_instance(   a,v,n,i,w,j,u,b,c,e,limit) {
    if(instance<0) return
    printf "me=%d instance=%d state=%s source=%s",cls,instance,state,sources
    for(a=1;a<=16;a++) if((cls,a) in label) {
        v=(a in values)?values[a]:"absent"
        if(a==1 && cls==84 && filter!="") {
            if(!("3" in values) || values[3]!~/^[0-9]+$/ || values[3]+0>12) v="invalid-count"
            else {
                v=""; for(i=1;i<=values[3]+0;i++) {
                    w=hex(substr(filter,4*i-3,4)); if(i>1) v=v ","; v=v sprintf("%04x",w)
                }
                if(v=="") v="empty"
            }
        }
        printf " %s=%s",label[cls,a],v
    }
    if(overrides!="") printf " profile_attrs=%s",overrides
    print ""
    if(cls==171 && table!="") for(i=1;i<=length(table);i+=32) {
        if(++total_rows>256) {clipped=1;break}
        u=hex(substr(table,i,8)); b=hex(substr(table,i+8,8))
        c=hex(substr(table,i+16,8)); e=hex(substr(table,i+24,8))
        printf "evto=%.0f row=%d match_outer=%d/%d/%d match_inner=%d/%d/%d ethertype_code=%d extended_code=%d remove_code=%d",instance,(i-1)/32,bits(u,28,4),bits(u,15,13),bits(u,12,3),bits(b,28,4),bits(b,15,13),bits(b,12,3),bits(b,0,4),bits(b,4,8),bits(c,30,2)
        printf " set_outer=%d/%d/%d set_inner=%d/%d/%d\n",bits(c,16,4),bits(c,3,13),bits(c,0,3),bits(e,16,4),bits(e,3,13),bits(e,0,3)
    }
    clear_instance()
}
BEGIN {
    power[0]=1; for(i=1;i<=32;i++) power[i]=2*power[i-1]
    fields(47,"bridge port tp_type tp - - - - - - outbound_td inbound_td","2 1 1 2 0 0 0 0 0 0 2 2")
    fields(84,"listed_tci_hex forward_op entries","24 1 1")
    fields(130,"tp p0 p1 p2 p3 p4 p5 p6 p7 unmarked dscp_to_pbit default_pbit tp_type","2 2 2 2 2 2 2 2 2 1 24 1 1")
    fields(171,"association - input_tpid output_tpid downstream rows associated_me dscp_to_pbit","1 0 2 2 1 16 2 24")
    fields(266,"ctp iw_option service_profile iw_tp - - gal","2 1 2 2 0 0 2")
    fields(281,"ctp iw_option service_profile iw_tp - - gal","2 1 2 2 0 0 2")
    fields(268,"gem tcont direction upstream_tm upstream_td - downstream_queue - downstream_td","2 2 1 2 2 0 2 0 2")
    fields(280,"cir pir cbs pbs colour ingress_mark egress_mark meter","4 4 4 4 1 1 1 1")
    fields(262,"alloc mode policy","2 1 1")
    split("47 84 130 171 266 268 281 280 262",classes," ")
    clear_instance()
    print "service_graph=1 source=local_mib direction_counters=unmeasured wire_capture=no"
}
$1=="BEGIN_CLASS" {
    if(cls || $2!=classes[++sections]) bad=1
    cls=$2+0; recorded=0; instances=0; last=-1; summary=0; next
}
$1=="ME" && cls {
    print_instance()
    st=token("state")
    if($2!=cls || $3!="instance" || !uint($4) || $4>65535 || ($4+0)<=last || (st!="present" && st!="masked")) {bad=1;next}
    sources=token("source"); np=split(sources,parts,"[+]")
    for(p=1;p<=np;p++) if(parts[p]!~/^(native|stored|profile|huawei|opaque|vendor-policy)$/) {bad=1;sources="unknown";break}
    instance=$4+0; last=instance; state=st; instances++; next
}
$1=="attribute" && cls {
    a=$2+0
    if(instance<0 || !uint($2) || state!="present") {bad=1;next}
    if(!((cls,a) in label)) next
    if(a in values) {bad=1;next}
    src=token("source"); if(src=="profile") {if(overrides!="") overrides=overrides ","; overrides=overrides a}
    else if(src!="native") {bad=1;next}
    st=token("state")
    if(st=="masked" || st=="unavailable" || st=="counted-only") {values[a]=st;next}
    s=tolower(token("value")); n=token("length"); table_field=(cls==171 && a==6)
    if(table_field && n=="0" && s=="-") s=""
    if(!uint(n) || s~/[^0-9a-f]/ || length(s)!=2*n || ($4!=(table_field?"table":"scalar")) ||
       (table_field ? (n%16 || (n+0)>16384) : (n+0)!=width[cls,a])) {bad=1;values[a]="invalid";next}
    if(table_field) {table=s;values[a]=n/16}
    else if(cls==84 && a==1) {filter=s;values[a]="present"}
    else if((cls==130 && a==11) || (cls==171 && a==8)) {
        v=""; for(i=1;i<=48;i+=6) {
            group=hex(substr(s,i,6))
            for(j=7;j>=0;j--) v=v bits(group,3*j,3)
        }
        values[a]=v
    } else values[a]=sprintf("%.0f",hex(s))
    next
}
$1=="#" && cls {
    print_instance()
    ep=token("epoch"); first=token("value_generation_start"); ending=token("value_generation_end")
    if(summary || token("enumeration")!="complete" || token("upload_rows_dropped")!="0" ||
       !uint(token("instances")) || token("instances")+0!=instances || !uint(ep) || ep+0==0 ||
       !uint(first) || !uint(ending)) {bad=1;next}
    summary=1
    if(sections==1) {initial_epoch=ep;initial_gen=first}
    if(ep!=initial_epoch) epoch_changed=1
    if(first!=initial_gen || first!=ending) gen_changed=1
    printf "class=%d instances=%d epoch=%.0f generation=%.0f..%.0f\n",cls,instances,ep,first,ending
    next
}
$1=="END_CLASS" {
    if($2!=cls || $3!="0" || !summary) bad=1
    clear_instance();cls=0;next
}
END {
    if(sections!=9 || cls || bad) status="incomplete"
    else if(clipped) status="output-limited"
    else if(epoch_changed || gen_changed) status="changed"
    else status="stable-counters"
    printf "capture=%s epoch_changed=%d value_generation_changed=%d\n",status,epoch_changed+0,gen_changed+0
    if(status!="stable-counters") exit 1
}'
