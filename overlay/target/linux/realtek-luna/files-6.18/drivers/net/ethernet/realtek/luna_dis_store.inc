// SPDX-License-Identifier: GPL-2.0-only
/* The PLOAM event path only updates memory and wakes a worker. The helper
 * records the decision in the user filesystem before returning its cookie. */
enum luna_dis_request {
	LUNA_DIS_IDLE,
	LUNA_DIS_RESTORE,
	LUNA_DIS_DISABLE,
	LUNA_DIS_ENABLE
};

static struct proc_dir_entry *luna_dis_proc;
static enum luna_dis_request luna_dis_request;
static u32 luna_dis_epoch, luna_dis_cookie;
static u8 luna_dis_serial[8];
static void luna_dis_sync_work(struct work_struct *work);
static DECLARE_DELAYED_WORK(luna_dis_work, luna_dis_sync_work);
static void luna_dis_applied(bool blocked);

static void luna_dis_schedule(unsigned long delay)
{
	if (READ_ONCE(luna_dis_proc) && !READ_ONCE(luna_stopping))
		mod_delayed_work(system_long_wq, &luna_dis_work, delay);
}

static void luna_dis_sync_work(struct work_struct *work)
{
	char *argv[] = { "/usr/libexec/gpon-dis-sync", "sync", NULL };
	char *envp[] = { "HOME=/", "PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL };
	u32 epoch, cookie;
	unsigned long retry;
	int err;

	spin_lock_bh(&luna_fsm_lock);
	epoch = luna_dis_epoch;
	cookie = luna_dis_cookie;
	if (luna_dis_request == LUNA_DIS_IDLE || READ_ONCE(luna_stopping)) {
		spin_unlock_bh(&luna_fsm_lock);
		return;
	}
	spin_unlock_bh(&luna_fsm_lock);
	err = call_usermodehelper(argv[0], argv, envp, UMH_WAIT_EXEC);
	/* The provisioning package invokes the helper on installation/startup.
	 * A kernel module installed alone can stay inhibited without polling. */
	spin_lock_bh(&luna_fsm_lock);
	retry = epoch == luna_dis_epoch && cookie == luna_dis_cookie ? 10 * HZ : 0;
	if (luna_dis_request != LUNA_DIS_IDLE && err != -ENOENT)
		luna_dis_schedule(retry);
	spin_unlock_bh(&luna_fsm_lock);
}

static u32 luna_dis_changed(void *unused, bool disabled, const u8 serial[8])
{
	lockdep_assert_held(&luna_fsm_lock);
	if (disabled)
		luna_dis_applied(true);
	if (!++luna_dis_cookie) {
		if (!++luna_dis_epoch)
			luna_dis_epoch++;
		luna_dis_cookie++;
	}
	memcpy(luna_dis_serial, serial, sizeof(luna_dis_serial));
	luna_dis_request = disabled ? LUNA_DIS_DISABLE : LUNA_DIS_ENABLE;
	luna_dis_schedule(0);
	return luna_dis_cookie;
}

static int luna_dis_show(struct seq_file *s, void *unused)
{
	u8 serial[8];
	u32 epoch, cookie;
	enum luna_dis_request request;

	spin_lock_bh(&luna_fsm_lock);
	epoch = luna_dis_epoch;
	cookie = luna_dis_cookie;
	request = luna_dis_request;
	memcpy(serial, luna_dis_serial, sizeof(serial));
	spin_unlock_bh(&luna_fsm_lock);
	if (request == LUNA_DIS_RESTORE || request == LUNA_DIS_IDLE)
		seq_printf(s, "%u %s\n", epoch,
			   request == LUNA_DIS_RESTORE ? "restore" : "idle");
	else
		seq_printf(s, "%u %u %s %*phN\n", epoch, cookie,
			   request == LUNA_DIS_DISABLE ? "disable" : "enable",
			   8, serial);
	return 0;
}

static int luna_dis_open(struct inode *inode, struct file *file)
{
	return single_open(file, luna_dis_show, NULL);
}

static ssize_t luna_dis_write(struct file *file, const char __user *buf,
			      size_t count, loff_t *ppos)
{
	char line[80], *cursor = line, *op, *generation, *value, *sn;
	u32 epoch, cookie = 0;
	u8 serial[8];
	bool restore, blocked = false, applied = false;

	if (!count || count >= sizeof(line))
		return -EINVAL;
	if (copy_from_user(line, buf, count))
		return -EFAULT;
	if (memchr(line, 0, count))
		return -EINVAL;
	line[count] = 0;
	if (line[count - 1] == '\n')
		line[count - 1] = 0;
	op = strsep(&cursor, " ");
	generation = strsep(&cursor, " ");
	value = strsep(&cursor, " ");
	if (!generation || !value || kstrtou32(generation, 10, &epoch) ||
	    !epoch)
		return -EINVAL;
	restore = !strcmp(op, "restore");
	if (restore && !strcmp(value, "disabled")) {
		sn = strsep(&cursor, " ");
		if (!sn || strlen(sn) != 16 || hex2bin(serial, sn, 8))
			return -EINVAL;
		blocked = true;
	} else if (restore) {
		if (strcmp(value, "clear"))
			return -EINVAL;
	} else if (strcmp(op, "ack") || kstrtou32(value, 10, &cookie) ||
		   !cookie) {
		return -EINVAL;
	}
	if (cursor)
		return -EINVAL;

	spin_lock_bh(&luna_fsm_lock);
	if (epoch == luna_dis_epoch && !READ_ONCE(luna_stopping)) {
		if (restore && luna_dis_request == LUNA_DIS_RESTORE) {
			applied = gpon_ploam_dis_restore(
				&luna_ploam, blocked ? serial : NULL,
				luna_loss_now_ms());
			if (applied)
				luna_dis_request = LUNA_DIS_IDLE;
		} else if (!restore &&
			   (luna_dis_request == LUNA_DIS_DISABLE ||
			    luna_dis_request == LUNA_DIS_ENABLE) &&
			   cookie == luna_dis_cookie) {
			applied = gpon_ploam_dis_committed(&luna_ploam, cookie,
							   luna_loss_now_ms());
			/* A completed DIS can publish a deferred enable in this call. */
			if (applied && cookie == luna_dis_cookie)
				luna_dis_request = LUNA_DIS_IDLE;
		}
		if (applied)
			luna_dis_applied(luna_ploam.state == GPON_O7_EMERGENCY);
	}
	spin_unlock_bh(&luna_fsm_lock);
	return applied ? (ssize_t)count : -ESTALE;
}

static const struct proc_ops luna_dis_ops = {
	.proc_open = luna_dis_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = luna_dis_write,
};

static void luna_dis_register(void)
{
	if (!++luna_dis_epoch)
		luna_dis_epoch++;
	luna_dis_request = LUNA_DIS_RESTORE;
	luna_dis_proc =
		proc_create("gpon_dis_state", 0600, NULL, &luna_dis_ops);
	if (luna_dis_proc)
		luna_dis_schedule(0);
	else
		pr_err("luna-gpon: emergency stop storage unavailable\n");
}

static void luna_dis_unregister(void)
{
	struct proc_dir_entry *entry = xchg(&luna_dis_proc, NULL);

	proc_remove(entry);
	cancel_delayed_work_sync(&luna_dis_work);
}
