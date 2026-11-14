/* SPDX-License-Identifier: MIT */
extern int hg1_startup_watch_close(void);
extern int printk(const char *, ...);

int hg1_startup_report_init(void)
{
    int result = hg1_startup_watch_close();
    if (result == -22)
        printk("<6>HG1START_REPORT no active capture\n");
    else
        printk("<6>HG1START_CLOSE result=%d\n", result);
    /* Always dispose of the report object. The watcher stays resident. */
    return result ? result : -125;
}
