// SPDX-License-Identifier: GPL-2.0-or-later
/* Per-open, read-only MIB inspection. Lock order: context then model lock. */
static_assert(sizeof(struct gpon_mib_dump_entry) == 12);
static_assert(sizeof(struct gpon_mib_dump) == 792);
static_assert(offsetof(struct gpon_mib_dump, entries) == 24);
static_assert(sizeof(struct gpon_mib_snapshot) == 4128);
static_assert(offsetof(struct gpon_mib_snapshot, value) == 32);
static_assert(GPON_MIB_TABLE == 4);

struct luna_mib_context {
	struct mutex lock;
	bool bound, snapshot_valid;
	u32 incarnation, epoch, snapshot_id, table_len;
	u16 class_filter, table_class, table_instance;
	u8 table_attribute;
	u8 *table;
};

static int luna_mib_open(struct inode *inode, struct file *file)
{
	struct luna_mib_context *ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);

	if (!ctx)
		return -ENOMEM;
	mutex_init(&ctx->lock);
	file->private_data = ctx;
	return 0;
}

static int luna_mib_release(struct inode *inode, struct file *file)
{
	struct luna_mib_context *ctx = file->private_data;

	kvfree(ctx->table);
	mutex_destroy(&ctx->lock);
	kfree(ctx);
	return 0;
}

/* Caller holds both locks. No model pointer is stored in the context. */
static int luna_mib_bound_locked(const struct luna_mib_context *ctx, u32 epoch)
{
	if (!ctx->bound)
		return -EINVAL;
	if (!luna_omci.onu)
		return -ENODEV;
	if (ctx->incarnation != luna_mib_incarnation || epoch != ctx->epoch ||
	    ctx->epoch != luna_omci.onu->mib_epoch)
		return -EAGAIN;
	return 0;
}

static long luna_mib_dump_ioctl(struct file *file, void __user *user)
{
	struct luna_mib_context *ctx = file->private_data;
	struct gpon_mib_dump *request;
	unsigned long flags;
	bool established = false;
	int ret = 0;

	request = kzalloc(sizeof(*request), GFP_KERNEL);
	if (!request)
		return -ENOMEM;
	if (copy_from_user(request, user, sizeof(*request))) {
		ret = -EFAULT;
		goto free;
	}
	if (!request->count || request->count > GPON_MIB_DUMP_BATCH ||
	    request->after_attribute > 16 || request->reserved ||
	    request->reserved2 || request->reserved3) {
		ret = -EINVAL;
		goto free;
	}
	memset(request->entries, 0, sizeof(request->entries));
	request->status = GPON_MIB_DUMP_MORE;
	request->rows_dropped = 0;
	request->value_gen = 0;

	mutex_lock(&ctx->lock);
	spin_lock_irqsave(&luna_omci_lock, flags);
	if (!luna_omci.onu) {
		ret = -ENODEV;
		goto unlock;
	}
	if (!request->epoch) {
		if (ctx->bound) {
			ret = -EINVAL;
			goto unlock;
		}
		ctx->bound = true;
		established = true;
		ctx->incarnation = luna_mib_incarnation;
		ctx->epoch = luna_omci.onu->mib_epoch;
		ctx->class_filter = request->class_filter;
		request->epoch = ctx->epoch;
	}
	ret = luna_mib_bound_locked(ctx, request->epoch);
	if (!ret && request->class_filter != ctx->class_filter)
		ret = -EINVAL;
	if (!ret)
		omci_mib_dump_meta(luna_omci.onu, request);
unlock:
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	if (!ret && copy_to_user(user, request, sizeof(*request)))
		ret = -EFAULT;
	/* Keep binding and copy-back in one context transaction. Rolling back
	 * after dropping this mutex could discard another thread's capture. */
	if (ret && established) {
		ctx->bound = false;
		ctx->incarnation = ctx->epoch = 0;
		ctx->class_filter = 0;
	}
	mutex_unlock(&ctx->lock);
free:
	kfree(request);
	return ret;
}

static long luna_mib_snapshot_ioctl(struct file *file, void __user *user)
{
	struct luna_mib_context *ctx = file->private_data;
	struct gpon_mib_snapshot *request;
	unsigned long flags;
	int ret = 0;

	/* A 4128-byte request must not consume half the MIPS kernel stack. */
	request = kzalloc(sizeof(*request), GFP_KERNEL);
	if (!request)
		return -ENOMEM;
	if (copy_from_user(request, user, sizeof(*request))) {
		ret = -EFAULT;
		goto free;
	}
	if (!request->class_id || request->reserved[0] || request->reserved[1] ||
	    request->op < GPON_MIB_SNAPSHOT_TAKE || request->op > GPON_MIB_SNAPSHOT_BODY ||
	    (request->op == GPON_MIB_SNAPSHOT_BODY ? request->attribute != 0 :
	     (!request->attribute || request->attribute > 16)) ||
	    (request->op != GPON_MIB_SNAPSHOT_READ &&
	     (request->offset || request->length || request->snapshot_id)) ||
	    (request->op == GPON_MIB_SNAPSHOT_READ &&
	     (!request->length || request->length > sizeof(request->value)))) {
		ret = -EINVAL;
		goto free;
	}
	memset(request->value, 0, sizeof(request->value));
	request->total_len = request->value_len = 0;
	mutex_lock(&ctx->lock);
	if (!ctx->bound) {
		ret = -EINVAL;
		goto unlock_context;
	}
	if (request->epoch != ctx->epoch) {
		ret = -EAGAIN;
		goto unlock_context;
	}
	if (ctx->class_filter && request->class_id != ctx->class_filter) {
		ret = -EINVAL;
		goto unlock_context;
	}
	if (request->op == GPON_MIB_SNAPSHOT_READ) {
		spin_lock_irqsave(&luna_omci_lock, flags);
		ret = luna_mib_bound_locked(ctx, request->epoch);
		spin_unlock_irqrestore(&luna_omci_lock, flags);
		if (ret)
			goto unlock_context;
		if (!ctx->snapshot_valid || !request->snapshot_id ||
		    request->snapshot_id != ctx->snapshot_id) {
			ret = -EAGAIN;
			goto unlock_context;
		}
		if (request->class_id != ctx->table_class ||
		    request->instance != ctx->table_instance ||
		    request->attribute != ctx->table_attribute ||
		    request->offset > ctx->table_len ||
		    request->length > ctx->table_len - request->offset) {
			ret = -EINVAL;
			goto unlock_context;
		}
		memcpy(request->value, ctx->table + request->offset, request->length);
		request->value_len = request->length;
		request->total_len = ctx->table_len;
		goto unlock_context;
	}

	request->snapshot_id = 0;
	request->offset = request->length = 0;
	if (request->op == GPON_MIB_SNAPSHOT_TAKE) {
		/* A failed replacement cannot leave an ID referring to wiped bytes. */
		ctx->snapshot_valid = false;
		ctx->table_len = 0;
		ctx->snapshot_id = omci_mib_generation_next(ctx->snapshot_id);
		if (!ctx->table)
			ctx->table = kvmalloc(GPON_MIB_MAX_DATA, GFP_KERNEL);
		if (!ctx->table) {
			ret = -ENOMEM;
			goto unlock_context;
		}
		memset(ctx->table, 0, GPON_MIB_MAX_DATA);
	}
	spin_lock_irqsave(&luna_omci_lock, flags);
	ret = luna_mib_bound_locked(ctx, request->epoch);
	if (!ret)
		ret = omci_mib_snapshot_copy(luna_omci.onu, request,
					     ctx->table, GPON_MIB_MAX_DATA);
	spin_unlock_irqrestore(&luna_omci_lock, flags);
	if (!ret && request->op == GPON_MIB_SNAPSHOT_TAKE) {
		if (request->total_len > GPON_MIB_MAX_DATA) {
			ret = -EOVERFLOW;
			goto unlock_context;
		}
		ctx->table_len = request->total_len;
		ctx->table_class = request->class_id;
		ctx->table_instance = request->instance;
		ctx->table_attribute = request->attribute;
		ctx->snapshot_valid = true;
		request->snapshot_id = ctx->snapshot_id;
	}
	/* BODY is returned inline and leaves any existing table snapshot intact. */
unlock_context:
	mutex_unlock(&ctx->lock);
	if (!ret && copy_to_user(user, request, sizeof(*request)))
		ret = -EFAULT;
free:
	kfree(request);
	return ret;
}
