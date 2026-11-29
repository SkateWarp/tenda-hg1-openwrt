/* SPDX-License-Identifier: GPL-2.0-only */
/* Each open file owns its own answer; writing a VID never changes the device. */
struct luna_owner_query {
	struct mutex lock;
	char reply[80];
	size_t length;
};

static int luna_owner_open(struct inode *inode, struct file *file)
{
	struct luna_owner_query *q = kzalloc(sizeof(*q), GFP_KERNEL);

	if (!q)
		return -ENOMEM;
	mutex_init(&q->lock);
	file->private_data = q;
	return nonseekable_open(inode, file);
}

static ssize_t luna_owner_write(struct file *file, const char __user *buf,
				size_t count, loff_t *pos)
{
	struct luna_owner_query *q = file->private_data;
	struct luna_upstream_owner owner;
	unsigned long flags;
	bool found = false;
	u16 vid;
	int ret;

	mutex_lock(&q->lock);
	q->length = 0;
	*pos = 0;
	if (count > 5 || !count) {
		ret = -EINVAL;
		goto out;
	}
	ret = kstrtou16_from_user(buf, count, 10, &vid);
	if (ret || !vid || vid >= 4095) {
		ret = -EINVAL;
		goto out;
	}
	mutex_lock(&bosa_lock);
	if (!luna_stopping && !luna_nic_reset_pending) {
		spin_lock_bh(&luna_fsm_lock);
		spin_lock_irqsave(&luna_omci_lock, flags);
		found = luna_upstream_owner_locked(vid, &owner);
		spin_unlock_irqrestore(&luna_omci_lock, flags);
		spin_unlock_bh(&luna_fsm_lock);
	}
	mutex_unlock(&bosa_lock);
	if (found)
		q->length = scnprintf(q->reply, sizeof(q->reply),
				      "vid=%u gem=%u alloc=%u sid=%u qid=%u\n",
				      vid, owner.gem, owner.alloc, owner.flow, owner.qid);
	else
		q->length = scnprintf(q->reply, sizeof(q->reply), "vid=%u unavailable\n", vid);
	ret = count;
out:
	mutex_unlock(&q->lock);
	return ret;
}

static ssize_t luna_owner_read(struct file *file, char __user *buf,
			       size_t count, loff_t *pos)
{
	struct luna_owner_query *q = file->private_data;
	ssize_t ret;

	mutex_lock(&q->lock);
	ret = simple_read_from_buffer(buf, count, pos, q->reply, q->length);
	mutex_unlock(&q->lock);
	return ret;
}

static int luna_owner_release(struct inode *inode, struct file *file)
{
	kfree(file->private_data);
	return 0;
}

static const struct proc_ops luna_owner_ops = {
	.proc_open = luna_owner_open,
	.proc_write = luna_owner_write,
	.proc_read = luna_owner_read,
	.proc_release = luna_owner_release,
};
