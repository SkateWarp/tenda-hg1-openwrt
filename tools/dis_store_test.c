// SPDX-License-Identifier: GPL-2.0-only
/* Run the RTL storage handoff with a mock PLOAM consumer and worker. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <sys/types.h>

typedef uint8_t u8;
typedef uint32_t u32;
#define loff_t int64_t
#define __user
#define READ_ONCE(x) (x)
#define HZ 100
#define GPON_O7_EMERGENCY 7
#define UMH_WAIT_EXEC 1
#define pr_err(...) ((void)0)
struct work_struct { int unused; };
struct file { int unused; };
struct inode { int unused; };
struct proc_dir_entry { int unused; };
struct seq_file { char text[90]; };
struct proc_ops {
    int (*proc_open)(struct inode *, struct file *);
    ssize_t (*proc_write)(struct file *, const char *, size_t, loff_t *);
    void *proc_read, *proc_lseek, *proc_release;
};
#define seq_read NULL
#define seq_lseek NULL
#define single_release NULL
#define single_open(file, show, arg) 0
#define DECLARE_DELAYED_WORK(name, fn) struct work_struct name
#define xchg(ptr, value) __extension__({ __typeof__(*(ptr)) old = *(ptr); *(ptr) = (value); old; })
#define copy_from_user(d,s,n) (memcpy(d,s,n), 0)
static bool luna_stopping, held, last_pin, deferred;
static int luna_fsm_lock, system_long_wq;
static unsigned int launches;
static unsigned long delay_requested;
static struct proc_dir_entry node;
static struct { int state; } luna_ploam;
static u8 blocked_sn[8] = {1, 2, 3, 4, 5, 6, 7, 8};
static u32 core_cookie;
static void spin_lock_bh(int *lock) { assert(!held); held = true; }
static void spin_unlock_bh(int *lock) { assert(held); held = false; }
static void lockdep_assert_held(int *lock) { assert(held); }
static unsigned long luna_loss_now_ms(void) { return 123; }
static void proc_remove(struct proc_dir_entry *p) { assert(p == &node); }
static void cancel_delayed_work_sync(struct work_struct *p) {}
static void mod_delayed_work(int q, struct work_struct *w, unsigned long delay) { delay_requested=delay; }
static int call_usermodehelper(char *p, char **args, char **env, int flags)
{
    assert(!held && !strcmp(p, "/usr/libexec/gpon-dis-sync") && !strcmp(args[1], "sync"));
    launches++; return 0;
}
static struct proc_dir_entry *proc_create(const char *name, int mode, void *parent, const struct proc_ops *ops)
{
    assert(!strcmp(name, "gpon_dis_state") && mode == 0600); return &node;
}
static int kstrtou32(const char *text, int base, u32 *out)
{
    char *end;
    if (!*text || *text == '-') return -EINVAL;
    errno=0;
    unsigned long long value=strtoull(text,&end,base);
    if (errno || *end || value>UINT32_MAX) return -EINVAL;
    *out=(u32)value; return 0;
}
static int hex2bin(u8 *dst, const char *src, int len)
{
    for (int i=0;i<len;i++) {
        const char *digits="0123456789abcdef";
        const char *hi=strchr(digits,src[2*i]), *lo=strchr(digits,src[2*i+1]);
        if (!hi || !lo) return -EINVAL;
        dst[i]=(hi-digits)*16+(lo-digits);
    }
    return 0;
}
static void seq_printf(struct seq_file *s,const char *fmt,...)
{
    va_list ap; va_start(ap,fmt);
    unsigned e=va_arg(ap,unsigned);
    if (!strstr(fmt,"%*phN")) {
        snprintf(s->text,sizeof(s->text),"%u %s\n",e,va_arg(ap,const char *));
    } else {
        unsigned c=va_arg(ap,unsigned);
        const char *verb=va_arg(ap,const char *);
        int width=va_arg(ap,int);
        const u8 *serial=va_arg(ap,const u8 *);
        int at=snprintf(s->text,sizeof(s->text),"%u %u %s ",e,c,verb);
        assert(width==8);
        for(int i=0;i<8;i++) at+=sprintf(s->text+at,"%02x",serial[i]);
        strcpy(s->text+at,"\n");
    }
    va_end(ap);
}
static u32 luna_dis_changed(void *,bool,const u8[8]);
static bool gpon_ploam_dis_restore(void *o,const u8 *sn,u32 ms)
{
    assert(held && ms==123);
    if (sn && memcmp(sn,blocked_sn,8)) return false;
    luna_ploam.state=sn?7:1; return true;
}
static bool gpon_ploam_dis_committed(void *o,u32 cookie,u32 ms)
{
    assert(held && ms==123 && cookie==core_cookie);
    if (deferred) {
        deferred=false;
        core_cookie=luna_dis_changed(NULL,false,blocked_sn);
    } else {
        luna_ploam.state=2;
    }
    return true;
}
#include "luna_dis_store.inc"
static void luna_dis_applied(bool blocked) { assert(held); last_pin=blocked; }
static ssize_t send_cmd(const char *s) { return luna_dis_write(NULL,s,strlen(s),NULL); }
static void status(const char *line)
{
    struct seq_file seq={0};
    luna_dis_show(&seq,NULL);
    assert(!strcmp(seq.text,line));
}
int main(void)
{
    luna_dis_register();
    status("1 restore\n");
    assert(send_cmd("restore 2 clear")==-ESTALE && send_cmd("ack 1 1")==-ESTALE);
    assert(send_cmd("restore 1 disabled abc")==-EINVAL && send_cmd("restore 1 clear extra")==-EINVAL);
    assert(send_cmd("restore 1 disabled 0000000000000000")==-ESTALE);
    assert(send_cmd("restore 1 disabled 0102030405060708\n")>0 && last_pin);
    status("1 idle\n");
    assert(send_cmd("restore 1 clear")==-ESTALE && last_pin);
    spin_lock_bh(&luna_fsm_lock);
    core_cookie=luna_dis_changed(NULL,true,blocked_sn);
    spin_unlock_bh(&luna_fsm_lock);
    status("1 1 disable 0102030405060708\n");
    luna_dis_sync_work(NULL);
    assert(launches==1 && delay_requested==10*HZ);
    deferred=true;
    assert(send_cmd("ack 1 1")>0 && last_pin);
    status("1 2 enable 0102030405060708\n");
    assert(send_cmd("ack 1 1")==-ESTALE && last_pin);
    assert(send_cmd("ack 1 2")>0 && !last_pin);
    status("1 idle\n");
    assert(send_cmd("ack 1 2")==-ESTALE);
    char nul[]="restore 1 clear\0x";
    assert(luna_dis_write(NULL,nul,sizeof(nul)-1,NULL)==-EINVAL);
    luna_dis_unregister();
    luna_dis_register();
    status("2 restore\n");
    assert(send_cmd("restore 1 clear")==-ESTALE);
    luna_stopping=true;
    assert(send_cmd("restore 2 clear")==-ESTALE);
    luna_stopping=false;
    assert(send_cmd("restore 2 clear")>0 && !last_pin);
    puts("Emergency stop storage handoff and stale completions passed.");
}
