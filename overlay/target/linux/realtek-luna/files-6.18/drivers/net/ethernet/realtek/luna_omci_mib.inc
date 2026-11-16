// SPDX-License-Identifier: GPL-2.0-or-later
/* Root-only access to the local OMCI profile and MIB. */

static_assert(sizeof(struct gpon_mib_rule) == 12);
static_assert(sizeof(struct gpon_mib_query) == 272);

#include "luna_omci_dump.inc"

/* An in-progress MIB upload may still reference the preceding profile. */
static struct gpon_mib_profile *luna_mib_retired;

static ssize_t luna_mib_write(struct file *file, const char __user *buf,
			      size_t len, loff_t *pos)
{
	struct gpon_mib_profile *profile, *old, *expired = NULL;
	const struct gpon_mib_profile *upload;
	unsigned long flags;
	int ret = 0;

	if (!capable(CAP_NET_ADMIN))
		return -EPERM;
	if (len < sizeof(*profile) || len > sizeof(*profile) + GPON_MIB_MAX_DATA)
		return -EMSGSIZE;
	profile = kvmalloc(len, GFP_KERNEL);
	if (!profile)
		return -ENOMEM;
	if (copy_from_user(profile, buf, len)) {
		ret = -EFAULT;
		goto free;
	}
	if (!omci_mib_profile_valid(profile, len)) {
		ret = -EINVAL;
		goto free;
	}
	spin_lock_irqsave(&luna_omci_lock, flags);
	upload = luna_omci.onu ? luna_omci.onu->mib_upload_profile : NULL;
	old = luna_mib_profile;
	if (luna_mib_retired != upload) {
		expired = luna_mib_retired;
		luna_mib_retired = NULL;
	}
	if (old && old == upload) {
		luna_mib_retired = old;
		old = NULL;
	}
	luna_mib_profile = profile;
	if (luna_omci.onu) {
		luna_omci.onu->mib_profile = profile;
		luna_omci.onu->mib_epoch = omci_mib_generation_next(luna_omci.onu->mib_epoch);
	}
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	profile = old;
free:
	kvfree(profile);
	kvfree(expired);
	return ret ? ret : (ssize_t)len;
}

static long luna_mib_ioctl(struct file *file, unsigned int command, unsigned long arg)
{
	struct luna_mib_context *ctx = file->private_data;
	struct gpon_mib_query query;
	void __user *user = (void __user *)arg;
	unsigned long flags;
	int ret = 0;

	if (!capable(CAP_NET_ADMIN))
		return -EPERM;
	if (command == GPON_MIB_DUMP)
		return luna_mib_dump_ioctl(file, user);
	if (command == GPON_MIB_SNAPSHOT)
		return luna_mib_snapshot_ioctl(file, user);
	if (command == GPON_MIB_CHECK) {
		struct gpon_mib_rule rule;

		if (copy_from_user(&rule, user, sizeof(rule)))
			return -EFAULT;
		return omci_mib_rule_valid(&rule) ? 0 : -EINVAL;
	}
	if (command != GPON_MIB_QUERY)
		return -ENOTTY;
	if (copy_from_user(&query, user, sizeof(query)))
		return -EFAULT;
	if (!query.class_id || !query.attribute || query.attribute > 16)
		return -EINVAL;

	/* Old unbound QUERY calls remain independent. A dump's scalar reads
	 * belong to its bound owner, epoch and class filter, like table captures. */
	mutex_lock(&ctx->lock);
	spin_lock_irqsave(&luna_omci_lock, flags);
	if (ctx->bound) {
		ret = luna_mib_bound_locked(ctx, ctx->epoch);
		if (!ret && ctx->class_filter && query.class_id != ctx->class_filter)
			ret = -EINVAL;
	} else if (!luna_omci.onu) {
		ret = -ENODEV;
	}
	if (!ret)
		omci_mib_query(luna_omci.onu, &query);
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	mutex_unlock(&ctx->lock);
	if (ret)
		return ret;

	return copy_to_user(user, &query, sizeof(query)) ? -EFAULT : 0;
}

static const struct file_operations luna_mib_fops = {
	.owner = THIS_MODULE,
	.open = luna_mib_open,
	.release = luna_mib_release,
	.write = luna_mib_write,
	.unlocked_ioctl = luna_mib_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = compat_ptr_ioctl,
#endif
};

static struct miscdevice luna_mib_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "omci-mib",
	.mode = 0600,
	.fops = &luna_mib_fops,
};

static bool luna_mib_registered;

static void __init luna_mib_init(void)
{
	int ret = misc_register(&luna_mib_device);

	if (ret)
		pr_warn("luna-gpon: cannot expose the local OMCI MIB (%d)\n", ret);
	else
		luna_mib_registered = true;
}

static void luna_mib_exit(void)
{
	struct gpon_mib_profile *profile, *retired;
	unsigned long flags;

	if (luna_mib_registered) {
		misc_deregister(&luna_mib_device);
		luna_mib_registered = false;
	}
	spin_lock_irqsave(&luna_omci_lock, flags);
	profile = luna_mib_profile;
	retired = luna_mib_retired;
	luna_mib_profile = NULL;
	luna_mib_retired = NULL;
	if (luna_omci.onu) {
		luna_omci.onu->mib_profile = NULL;
		luna_omci.onu->mib_upload_profile = NULL;
	}
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	kvfree(profile);
	kvfree(retired);
}
