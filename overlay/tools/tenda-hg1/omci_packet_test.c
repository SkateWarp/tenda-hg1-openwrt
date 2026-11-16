/* SPDX-License-Identifier: GPL-2.0-only */
/* Byte-level vectors, G.988 table cases and adversarial input lengths. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "gpon_omci_packet.h"

static unsigned checks, scenarios;
static u32 random_state = 0x28365917; /* non-BSS data for older QEMU loaders */
#define CHECK(x) do { checks++; assert(x); } while (0)
static struct gpon_vlan_program program;
static u8 frame[256], original[256];
static unsigned length;
static void put16(u8 *p, u16 n) { p[0]=n>>8;p[1]=n; }
static u32 random_value(void)
{
    random_state ^= random_state << 13; random_state ^= random_state >> 17;
    random_state ^= random_state << 5; return random_state;
}
static struct gpon_ext_vlan_row identity(unsigned tags)
{
    struct gpon_ext_vlan_row r = {0};
    r.f_out_pri=tags==2?8:15;r.f_in_pri=tags?8:15;
    r.f_out_vid=r.f_in_vid=4096;r.t_out_pri=r.t_in_pri=15;
    return r;
}
static void install(struct gpon_ext_vlan_row r, unsigned mode)
{
    memset(&program,0,sizeof(program));program.input_tpid=0x88a8;
    program.output_tpid=0x9100;program.downstream_mode=mode;program.rows=1;
    gpon_ext_vlan_row_encode(&r,program.row[0]);
    CHECK(gpon_vlan_program_valid(&program));scenarios++;
}
static void ethernet(unsigned tags, u16 ethertype)
{
    unsigned off=12+tags*4;
    memset(frame,0xa7,sizeof(frame));
    for(unsigned i=0;i<12;i++) frame[i]=0x31+i;
    for(unsigned i=0;i<tags;i++) {put16(frame+12+4*i,i?0x8100:0x88a8);put16(frame+14+4*i,100+i);}
    put16(frame+off,ethertype);length=off+2+48;
}
static struct gpon_vlan_packet parse(void)
{
    struct gpon_vlan_packet p;
    u16 tpids[2]={program.input_tpid,program.output_tpid};
    CHECK(gpon_packet_parse(frame,length,tpids,2,&p));return p;
}
static void unchanged(enum gpon_packet_result want, bool ds, struct gpon_vlan_packet *p)
{
    struct gpon_vlan_packet before=*p;
    CHECK(gpon_vlan_program_run(&program,ds,p)==want);
    CHECK(!memcmp(&before,p,sizeof(*p)));
}
static void tag(const struct gpon_vlan_packet *p, unsigned n,u16 tpid,u16 vid,u8 pri,u8 dei)
{
    CHECK(n<p->tags);CHECK(p->tag[n].tpid==tpid);
    CHECK(p->tag[n].tci==(u16)(vid|(u16)pri<<13|(u16)dei<<12));
}
static void on_wire(const struct gpon_vlan_packet *p)
{
    unsigned oldlen=length, oldoff=p->ether_offset;
    memcpy(original,frame,sizeof(frame));
    CHECK(gpon_packet_write(frame,&length,sizeof(frame),p));
    CHECK(length==oldlen-oldoff+12+4*p->tags);
    CHECK(!memcmp(frame,original,12));
    CHECK(!memcmp(frame+12+4*p->tags,original+oldoff,oldlen-oldoff));
    struct gpon_vlan_packet read=parse();CHECK(read.tags==p->tags);
    CHECK(!memcmp(read.tag,p->tag,sizeof(read.tag)));
}

static void directions(void)
{
    struct gpon_ext_vlan_row r=identity(1);
    r.f_in_vid=100;r.f_in_tpid=4;r.f_in_pri=3;r.t_remove=1;
    r.t_in_pri=5;r.t_in_vid=500;r.t_in_tpid=4;
    for(unsigned mode=0;mode<=8;mode++) {
        install(r,mode);ethernet(1,0x8863);put16(frame+12,0x8100);put16(frame+14,3u<<13|100);
        struct gpon_vlan_packet p=parse();
        CHECK(gpon_vlan_program_run(&program,false,&p)==GPON_PACKET_FORWARD);
        CHECK(p.tags==1);tag(&p,0,0x8100,500,5,0);on_wire(&p);
        p=parse();struct gpon_vlan_packet old=p;
        enum gpon_packet_result result=gpon_vlan_program_run(&program,true,&p);
        if(mode==8) {CHECK(result==GPON_PACKET_DISCARD);CHECK(!memcmp(&old,&p,sizeof(p)));continue;}
        CHECK(result==GPON_PACKET_FORWARD);
        tag(&p,0,0x8100,mode==1||mode==4||mode==7?500:100,mode==1||mode==3||mode==6?5:3,0);
        /* Mode 0 chooses pass-unmatched; modes 5..8 require discarding. */
        p=old;p.tag[0].tci=6u<<13|501;
        unchanged(mode<=4?GPON_PACKET_FORWARD:GPON_PACKET_DISCARD,true,&p);
        /* Only selected fields participate in modes 2..7. */
        p=old;p.tag[0].tci=6u<<13|500;
        result=gpon_vlan_program_run(&program,true,&p);
        CHECK(result==(mode==5||mode==7?GPON_PACKET_DISCARD:GPON_PACKET_FORWARD));
    }
    /* Unknown downstream modes and malformed program counts never change tags. */
    for(unsigned mode=9;mode<256;mode++) {
        program.downstream_mode=mode;struct gpon_vlan_packet p=parse();
        CHECK(!gpon_vlan_program_valid(&program));unchanged(GPON_PACKET_INVALID,true,&p);
    }
}

static void table_cases(void)
{
    /* Exact inverse examples: 0..2 input tags, strip 0..N, add 0..2.
     * Fixed input priorities remove many-to-one ambiguity for this round trip. */
    for(unsigned n=0;n<=2;n++)for(unsigned remove=0;remove<=n;remove++)for(unsigned add=0;add<=2;add++) {
        struct gpon_ext_vlan_row r=identity(n);
        if(n==2) {r.f_out_vid=100;r.f_out_pri=2;r.f_out_tpid=7;}
        if(n) {r.f_in_vid=n==2?101:100;r.f_in_pri=3;r.f_in_tpid=4;}
        r.t_remove=remove;
        if(add) {r.t_in_vid=500;r.t_in_pri=6;r.t_in_tpid=4;}
        if(add==2) {r.t_out_vid=600;r.t_out_pri=7;r.t_out_tpid=7;}
        install(r,2);ethernet(n,0x888e);
        if(n==2) {put16(frame+14,2u<<13|1u<<12|100);put16(frame+18,3u<<13|101);}
        if(n==1) {put16(frame+12,0x8100);put16(frame+14,3u<<13|100);}
        struct gpon_vlan_packet p=parse(), before=p;
        CHECK(gpon_vlan_program_run(&program,false,&p)==GPON_PACKET_FORWARD);
        CHECK(p.tags==n-remove+add);
        if(add==2)tag(&p,0,0x9100,600,7,1);
        if(add)tag(&p,add-1,0x8100,500,6,0);
        for(unsigned i=0;i<n-remove;i++)CHECK(!memcmp(&p.tag[add+i],&before.tag[remove+i],sizeof(p.tag[0])));
        on_wire(&p);p=parse();
        CHECK(gpon_vlan_program_run(&program,true,&p)==GPON_PACKET_FORWARD);
        CHECK(p.tags==before.tags && !memcmp(p.tag,before.tag,sizeof(p.tag)));
        on_wire(&p);
    }
    /* A copied priority takes precedence over the tag remaining after pop. */
    struct gpon_ext_vlan_row r=identity(1);r.f_in_vid=100;
    r.t_in_pri=8;r.t_in_vid=500;r.t_in_tpid=4;
    install(r,2);ethernet(2,0x8864);put16(frame+12,0x8100);
    put16(frame+14,7u<<13|500);put16(frame+18,2u<<13|100);
    struct gpon_vlan_packet p=parse();
    CHECK(gpon_vlan_program_run(&program,true,&p)==GPON_PACKET_FORWARD);
    CHECK(p.tags==1);tag(&p,0,0x8100,100,7,0);
    program.downstream_mode=3;p=parse();
    CHECK(gpon_vlan_program_run(&program,true,&p)==GPON_PACKET_FORWARD);
    CHECK(p.tags==1);tag(&p,0,0x8100,100,2,0); // VID-only keeps the surviving priority
    /* A lost, unconstrained VID or priority becomes the lowest legal value. */
    r=identity(1);r.t_remove=1;r.t_in_pri=5;r.t_in_vid=500;r.t_in_tpid=4;
    install(r,2);ethernet(1,0x0806);put16(frame+12,0x8100);put16(frame+14,5u<<13|500);
    p=parse();CHECK(gpon_vlan_program_run(&program,true,&p)==GPON_PACKET_FORWARD);
    tag(&p,0,0x8100,0,0,0);
    /* Swap all fields in a pair of tags, including TPID and DEI. */
    r=identity(2);r.t_remove=2;r.t_out_pri=8;r.t_out_vid=4096;r.t_out_tpid=0;
    r.t_in_pri=9;r.t_in_vid=4097;r.t_in_tpid=1;
    install(r,2);ethernet(2,0x86dd);put16(frame+14,2u<<13|1u<<12|100);put16(frame+18,3u<<13|101);
    p=parse();CHECK(gpon_vlan_program_run(&program,false,&p)==GPON_PACKET_FORWARD);
    tag(&p,0,0x8100,101,3,0);tag(&p,1,0x88a8,100,2,1);on_wire(&p);
    p=parse();CHECK(gpon_vlan_program_run(&program,true,&p)==GPON_PACKET_FORWARD);
    tag(&p,0,0x88a8,100,2,1);tag(&p,1,0x8100,101,3,0);
}

static void priority_only_structure(void)
{
    for(unsigned mode=4;mode<=7;mode+=3)for(unsigned n=0;n<=2;n++)
    for(unsigned remove=0;remove<=n;remove++)for(unsigned add=0;add<=2;add++) {
        struct gpon_ext_vlan_row r=identity(n);
        if(n==2) {r.f_out_pri=2;r.f_out_vid=100;}
        if(n) {r.f_in_pri=3;r.f_in_vid=101;}
        r.t_remove=remove;
        if(add) {r.t_in_pri=6;r.t_in_vid=500;r.t_in_tpid=4;}
        if(add==2) {r.t_out_pri=7;r.t_out_vid=600;r.t_out_tpid=4;}
        install(r,mode);ethernet(n,0x8863);
        if(n==2) {put16(frame+14,2u<<13|100);put16(frame+18,3u<<13|101);}
        if(n==1)put16(frame+14,3u<<13|101);
        struct gpon_vlan_packet p=parse();
        CHECK(gpon_vlan_program_run(&program,false,&p)==GPON_PACKET_FORWARD);
        struct gpon_vlan_packet on_ani=p;
        enum gpon_packet_result rc=gpon_vlan_program_run(&program,true,&p);
        if(!n&&!add)CHECK(rc==(mode==4?GPON_PACKET_FORWARD:GPON_PACKET_DISCARD));
        else CHECK(rc==GPON_PACKET_FORWARD);
        CHECK(p.tags==on_ani.tags);
        for(unsigned i=0;i<p.tags;i++) {
            CHECK((p.tag[i].tci&0x1fff)==(on_ani.tag[i].tci&0x1fff));
            CHECK(p.tag[i].tpid==on_ani.tag[i].tpid);
            int src=(int)n-(int)on_ani.tags+i;
            unsigned pri=on_ani.tag[i].tci>>13;
            if(src>=0 && (unsigned)src<remove && i<add)pri=n==2&&src==0?2:3;
            CHECK((p.tag[i].tci>>13)==pri);
        }
    }
}

static void all_vlans_and_priorities(void)
{
    struct gpon_ext_vlan_row r=identity(1);
    r.t_remove=1;r.t_in_pri=8;r.t_in_vid=4096;r.t_in_tpid=0;
    install(r,2);
    for(unsigned vid=0;vid<4096;vid++)for(unsigned pri=0;pri<8;pri++) {
        ethernet(1,0x8863);put16(frame+14,vid|pri<<13|(vid&1)<<12);
        struct gpon_vlan_packet p=parse(), before=p;
        CHECK(gpon_vlan_program_run(&program,false,&p)==GPON_PACKET_FORWARD);
        CHECK(!memcmp(p.tag,before.tag,sizeof(p.tag)));
        CHECK(gpon_vlan_program_run(&program,true,&p)==GPON_PACKET_FORWARD);
        CHECK(!memcmp(p.tag,before.tag,sizeof(p.tag)));scenarios++;
    }
    /* Exact filter is never an implicit mask: all 4,096 values are distinct. */
    r.f_in_vid=500;install(r,5);
    for(unsigned vid=0;vid<4096;vid++) {
        ethernet(1,0x8864);put16(frame+14,vid);struct gpon_vlan_packet p=parse();
        CHECK(gpon_vlan_program_run(&program,false,&p)==(vid==500?GPON_PACKET_FORWARD:GPON_PACKET_DISCARD));
    }
}

static void classifiers(void)
{
    static const u16 types[]={0x0800,0x8863,0x8864,0x0806,0x86dd,0x888e,0x1234};
    for(unsigned code=0;code<=5;code++) {
        struct gpon_ext_vlan_row r=identity(0);r.f_ethertype=code;r.t_remove=3;
        install(r,2);
        for(unsigned i=0;i<sizeof(types)/sizeof(types[0]);i++) {
            ethernet(0,types[i]);struct gpon_vlan_packet p=parse();
            /* A miss also drops without an upstream default; DS skips discards. */
            unchanged(GPON_PACKET_DISCARD,false,&p);unchanged(GPON_PACKET_FORWARD,true,&p);
            r.t_remove=0;r.t_in_pri=0;r.t_in_vid=500;r.t_in_tpid=4;install(r,2);
            bool match=!code||(code==1&&i==0)||(code==2&&(i==1||i==2))||(code==3&&i==3)||(code==4&&i==4)||(code==5&&i==5);
            CHECK(gpon_vlan_program_run(&program,false,&p)==(match?GPON_PACKET_FORWARD:GPON_PACKET_DISCARD));
            r.t_remove=3;install(r,2);scenarios++;
        }
    }
    /* An explicit EAPOL rule precedes an untagged default with a lower key. */
    struct gpon_ext_vlan_row def=identity(0),auth=def;auth.f_ethertype=5;auth.t_in_pri=0;auth.t_in_vid=9;auth.t_in_tpid=4;
    install(def,5);gpon_ext_vlan_row_encode(&auth,program.row[1]);program.rows=2;
    CHECK(gpon_vlan_program_valid(&program));ethernet(0,0x888e);struct gpon_vlan_packet p=parse();
    CHECK(gpon_vlan_program_run(&program,false,&p)==GPON_PACKET_FORWARD);tag(&p,0,0x8100,9,0,0);
    ethernet(0,0x1234);p=parse();unchanged(GPON_PACKET_FORWARD,false,&p);
    /* Untouched defaults must not turn DS drop-unmatched into pass-all. */
    unchanged(GPON_PACKET_DISCARD,true,&p);
    /* Competing inverses follow the first sorted upstream key. */
    struct gpon_ext_vlan_row a=identity(1);a.f_in_vid=100;a.t_remove=1;a.t_in_pri=8;a.t_in_vid=500;a.t_in_tpid=4;
    install(a,2);a.f_in_vid=200;gpon_ext_vlan_row_encode(&a,program.row[1]);program.rows=2;
    CHECK(gpon_vlan_program_valid(&program));ethernet(1,0x8864);put16(frame+12,0x8100);put16(frame+14,4u<<13|500);
    p=parse();CHECK(gpon_vlan_program_run(&program,true,&p)==GPON_PACKET_FORWARD);tag(&p,0,0x8100,100,4,0);
}

static void ip_frames(bool v6, bool ppp, u8 dscp)
{
    ethernet(0,ppp?0x8864:v6?0x86dd:0x0800);
    unsigned off=14;
    if(ppp) {frame[off]=0x11;frame[off+1]=0;put16(frame+off+2,1);put16(frame+off+4,2+(v6?48:28));put16(frame+off+6,v6?0x57:0x21);off+=8;}
    memset(frame+off,0,48);u8 *b=frame+off;
    if(v6) {b[0]=0x60|dscp>>2;b[1]=dscp<<6;put16(b+4,8);b[6]=17;b[7]=64;off+=40;}
    else {b[0]=0x45;b[1]=dscp<<2;put16(b+2,28);b[8]=64;b[9]=17;off+=20;}
    put16(frame+off,v6?546:68);put16(frame+off+2,v6?547:67);put16(frame+off+4,8);length=off+8;
}
static void ip_and_dscp(void)
{
    struct gpon_ext_vlan_row r=identity(0);r.t_in_pri=10;r.t_in_vid=500;r.t_in_tpid=4;
    install(r,2);
    /* 00 100 010 ... maps each DSCP to its low three bits, independently
     * encoded here as a bit stream instead of using the production decoder. */
    for(unsigned i=0;i<64;i++)for(unsigned bit=0;bit<3;bit++)
        program.dscp[(i*3+bit)/8]|=((i>> (2-bit))&1)<<(7-(i*3+bit)%8);
    for(unsigned v6=0;v6<2;v6++)for(unsigned ppp=0;ppp<2;ppp++)for(unsigned ds=0;ds<64;ds++) {
        ip_frames(v6,ppp,ds);struct gpon_vlan_packet p=parse();
        CHECK(p.dscp==ds && p.protocols==(GPON_PACKET_IP|(v6?GPON_PACKET_DHCP6:GPON_PACKET_DHCP4)));
        CHECK(gpon_packet_priority(&p,program.dscp,0,7)==(ds&7));
        CHECK(gpon_packet_priority(&p,program.dscp,1,6)==6);
        CHECK(gpon_vlan_program_run(&program,false,&p)==GPON_PACKET_FORWARD);
        tag(&p,0,0x8100,500,ds&7,0);CHECK(gpon_packet_priority(&p,program.dscp,1,0)==(ds&7));scenarios++;
    }
    for(unsigned v6=0;v6<2;v6++) {
        r.f_extended=v6?2:1;install(r,2);ip_frames(v6,false,40);
        struct gpon_vlan_packet p=parse();CHECK(gpon_vlan_program_run(&program,false,&p)==GPON_PACKET_FORWARD);
        /* A random UDP port, noninitial fragment or truncated IP cannot match. */
        put16(frame+(v6?54:34),123);put16(frame+(v6?56:36),456);p=parse();unchanged(GPON_PACKET_DISCARD,false,&p);
        ip_frames(v6,false,40);
        if(!v6) {put16(frame+20,1);p=parse();CHECK(p.protocols==GPON_PACKET_IP);unchanged(GPON_PACKET_DISCARD,false,&p);}
        ip_frames(v6,false,40);unsigned full=length;
        for(unsigned n=14;n<full;n++) {length=n;p=parse();CHECK(!(p.protocols&(GPON_PACKET_DHCP4|GPON_PACKET_DHCP6)));}
    }
    /* IPv6 hop-by-hop and atomic-fragment header traversal. */
    ip_frames(true,false,17);memmove(frame+62,frame+54,8);length+=8;
    frame[20]=0;put16(frame+18,16);memset(frame+54,0,8);frame[54]=17;
    struct gpon_vlan_packet p=parse();CHECK(p.protocols==(GPON_PACKET_IP|GPON_PACKET_DHCP6));
    frame[20]=44;p=parse();CHECK(p.protocols==(GPON_PACKET_IP|GPON_PACKET_DHCP6));
    put16(frame+56,8);p=parse();CHECK(p.protocols==GPON_PACKET_IP);
    frame[55]=255;frame[20]=0;p=parse();CHECK(p.protocols==GPON_PACKET_IP);
}

static void boundaries(void)
{
    struct gpon_ext_vlan_row r=identity(0);r.t_in_pri=0;r.t_in_vid=500;r.t_in_tpid=4;
    install(r,2);ethernet(0,0x888e);struct gpon_vlan_packet p=parse();
    CHECK(gpon_vlan_program_run(&program,false,&p)==GPON_PACKET_FORWARD);
    memcpy(original,frame,sizeof(frame));unsigned before=length;
    for(unsigned capacity=0;capacity<length+4;capacity++) {
        CHECK(!gpon_packet_write(frame,&length,capacity,&p));
        CHECK(length==before && !memcmp(frame,original,sizeof(frame)));
    }
    on_wire(&p);
    for(unsigned tags=0;tags<=4;tags++) {
        ethernet(tags,0x888e);unsigned full=length,header=14+tags*4;
        for(unsigned n=0;n<header;n++) {
            struct gpon_vlan_packet out,old;memset(&out,0xa5,sizeof(out));old=out;
            CHECK(!gpon_packet_parse(frame,n,NULL,0,&out));CHECK(!memcmp(&out,&old,sizeof(out)));
        }
        CHECK(gpon_packet_parse(frame,full,NULL,0,&p));CHECK(p.tags==tags);
    }
    ethernet(4,0x8100);CHECK(!gpon_packet_parse(frame,length,NULL,0,&p));
    ethernet(1,0x888e);put16(frame+12,0x9100);CHECK(gpon_packet_parse(frame,length,NULL,0,&p));CHECK(!p.tags);
    u16 tpid=0x9100;CHECK(gpon_packet_parse(frame,length,&tpid,1,&p));CHECK(p.tags==1);
    /* Prefix fuzzing reads no byte beyond the supplied end. */
    for(unsigned run=0;run<1200;run++) {
        u8 bytes[128];unsigned n=random_value()%sizeof(bytes);
        for(unsigned i=0;i<n;i++)bytes[i]=random_value();
        struct gpon_vlan_packet out;
        if(gpon_packet_parse(bytes,n,NULL,0,&out)) {
            CHECK(out.tags<=4 && out.ether_offset+2<=n);
            CHECK(gpon_vlan_program_run(&program,false,&out)<=GPON_PACKET_INVALID);
        }
        scenarios++;
    }
}
static void bridge_filters(void)
{
    /* Independent transcription of the normative action letters, rather
     * than the production compact opcode representation. */
    const char *letters="aca" "hhgg" "hhgg" "hhgg" "hhhhhh" "a" "jjjjjj" "hhhhhh";
    const u16 masks[34]={0,0,0,0xfff,0xfff,0xfff,0xfff,0xe000,0xe000,0xe000,0xe000,
        0xffff,0xffff,0xffff,0xffff,0xfff,0xfff,0xe000,0xe000,0xffff,0xffff,0,
        0xfff,0xfff,0xe000,0xe000,0xffff,0xffff,0xfff,0xfff,0xe000,0xe000,0xffff,0xffff};
    const bool untagged[34]={1,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,0,1,0,1,0,1,0,1,0,1,0,1,0};
    CHECK(strlen(letters)==34);
    struct gpon_vlan_admit a={.tci={3u<<13|500},.n=1};
    for(unsigned op=0;op<256;op++)for(unsigned egress=0;egress<2;egress++)for(unsigned known=0;known<2;known++) {
        a.fwd_op=op;ethernet(0,0x8863);struct gpon_vlan_packet p=parse();
        CHECK(gpon_vlan_admit_packet(&a,&p,egress,known)==(op>33?GPON_PACKET_INVALID:untagged[op]?GPON_PACKET_FORWARD:GPON_PACKET_DISCARD));
        if(op>33)continue;
        ethernet(1,0x8864);p=parse();
        for(unsigned flip=0;flip<4;flip++) {
            p.tag[0].tci=a.tci[0]^(flip==0?0:flip==1?1:flip==2?1u<<13:1u<<12);
            bool eq=(p.tag[0].tci&masks[op])==(a.tci[0]&masks[op]),pass;
            switch(letters[op]) {
                case 'a':pass=true;break;case 'c':pass=false;break;
                case 'g':pass=!egress||!eq;break;case 'h':pass=eq;break;
                default:pass=!egress||(eq&&known);break;
            }
            CHECK(gpon_vlan_admit_packet(&a,&p,egress,known)==(pass?GPON_PACKET_FORWARD:GPON_PACKET_DISCARD));
        }
        scenarios++;
    }
    a.fwd_op=0x10;ethernet(1,0x8863);struct gpon_vlan_packet p=parse();
    for(unsigned vid=0;vid<4096;vid++) {
        p.tag[0].tci=7u<<13|1u<<12|vid;
        CHECK(gpon_vlan_admit_packet(&a,&p,true,false)==(vid==500?GPON_PACKET_FORWARD:GPON_PACKET_DISCARD));
    }
    a.n=13;CHECK(gpon_vlan_admit_packet(&a,&p,true,false)==GPON_PACKET_INVALID);
}
static void legacy_vlan(void)
{
    struct gpon_legacy_vlan_program v={.tci=0xb1f4,.upstream_mode=1,.downstream_mode=1};
    static const u8 replaced[]={0x88,0xa8,0xb1,0xf4,0x81,0,0x30,0x29,0x88,0x64};
    static const u8 prepended[]={0x81,0,0xb1,0xf4,0x88,0xa8,0xa0,0x64,0x81,0,0x30,0x29,0x88,0x64};
    static const u8 stripped[]={0x81,0,0x30,0x29,0x88,0x64};
    for(unsigned mode=1;mode<=2;mode++) {
        ethernet(2,0x8864);put16(frame+14,0xa064);put16(frame+18,0x3029);
        struct gpon_vlan_packet p=parse();v.upstream_mode=mode;
        CHECK(gpon_legacy_vlan_program_valid(&v));
        CHECK(gpon_legacy_vlan_program_run(&v,false,&p)==GPON_PACKET_FORWARD);on_wire(&p);
        CHECK(!memcmp(frame+12,mode==1?replaced:prepended,mode==1?sizeof(replaced):sizeof(prepended)));
        scenarios++;
    }
    ethernet(2,0x8864);put16(frame+14,0xa064);put16(frame+18,0x3029);
    struct gpon_vlan_packet p=parse();
    /* Downstream strips any outer TCI, rather than filtering on v.tci. */
    CHECK(gpon_legacy_vlan_program_run(&v,true,&p)==GPON_PACKET_FORWARD);on_wire(&p);
    CHECK(!memcmp(frame+12,stripped,sizeof(stripped)));scenarios++;
    for(unsigned up=0;up<=2;up++)for(unsigned ds=0;ds<=1;ds++)for(unsigned n=0;n<=4;n++) {
        v.upstream_mode=up;v.downstream_mode=ds;
        for(unsigned downstream=0;downstream<2;downstream++) {
            ethernet(n,0x888e);p=parse();struct gpon_vlan_packet before=p;
            enum gpon_packet_result rc=gpon_legacy_vlan_program_run(&v,downstream,&p);
            if(!downstream && up==2 && n==4) {
                CHECK(rc==GPON_PACKET_DISCARD && !memcmp(&p,&before,sizeof(p)));
            } else {
                CHECK(rc==GPON_PACKET_FORWARD);
                if(downstream) {
                    CHECK(p.tags==n-(ds&&n));
                    for(unsigned i=0;i<p.tags;i++)CHECK(!memcmp(&p.tag[i],&before.tag[i+(ds&&n)],sizeof(p.tag[i])));
                } else if(up==1 && n) {
                    CHECK(p.tags==n && p.tag[0].tci==v.tci && p.tag[0].tpid==0x88a8);
                    CHECK(!memcmp(p.tag+1,before.tag+1,sizeof(p.tag)-sizeof(p.tag[0])));
                } else if(up) {
                    CHECK(p.tags==n+1 && p.tag[0].tci==v.tci && p.tag[0].tpid==0x8100);
                    CHECK(!memcmp(p.tag+1,before.tag,n*sizeof(p.tag[0])));
                } else CHECK(!memcmp(&p,&before,sizeof(p)));
                CHECK(p.ether_offset==before.ether_offset && p.ethertype==before.ethertype);
                on_wire(&p);
            }
            scenarios++;
        }
    }
    /* No VID, PCP or DEI bits may be interpreted as ME 171 sentinels. */
    for(unsigned tci=0;tci<=65535;tci++) {
        v.tci=tci;v.upstream_mode=1;v.downstream_mode=0;
        ethernet(1,0x8863);p=parse();
        CHECK(gpon_legacy_vlan_program_run(&v,false,&p)==GPON_PACKET_FORWARD);
        CHECK(p.tags==1 && p.tag[0].tci==tci && p.tag[0].tpid==0x88a8);
        v.upstream_mode=2;p.tags=0;
        CHECK(gpon_legacy_vlan_program_run(&v,false,&p)==GPON_PACKET_FORWARD);
        CHECK(p.tags==1 && p.tag[0].tci==tci && p.tag[0].tpid==0x8100);
        scenarios++;
    }
    for(unsigned up=0;up<256;up++)for(unsigned ds=0;ds<3;ds++) {
        v.upstream_mode=up;v.downstream_mode=ds;
        if(up<=2 && ds<=1)continue;
        struct gpon_vlan_packet before=p;
        CHECK(!gpon_legacy_vlan_program_valid(&v));
        CHECK(gpon_legacy_vlan_program_run(&v,false,&p)==GPON_PACKET_INVALID);
        CHECK(gpon_legacy_vlan_program_run(&v,true,&p)==GPON_PACKET_INVALID);
        CHECK(!memcmp(&p,&before,sizeof(p)));scenarios++;
    }
    v.upstream_mode=v.downstream_mode=0;p.tags=5;
    CHECK(gpon_legacy_vlan_program_run(&v,false,&p)==GPON_PACKET_INVALID);
    CHECK(!gpon_legacy_vlan_program_valid(NULL));
    CHECK(gpon_legacy_vlan_program_run(NULL,false,&p)==GPON_PACKET_INVALID);
    CHECK(gpon_legacy_vlan_program_run(&v,false,NULL)==GPON_PACKET_INVALID);
}

static void number(unsigned n)
{
    char buf[16],*p=buf+sizeof(buf);*--p=0;
    do {*--p='0'+n%10;n/=10;} while(n);puts(p);
}
int main(void)
{
#ifndef __mips__
    setbuf(stdout,NULL);
#endif
    directions();table_cases();priority_only_structure();all_vlans_and_priorities();classifiers();ip_and_dscp();boundaries();bridge_filters();legacy_vlan();
    puts("Production OMCI packet interpreter: PASS; assertions / scenarios:");
    number(checks);number(scenarios);return 0;
}
