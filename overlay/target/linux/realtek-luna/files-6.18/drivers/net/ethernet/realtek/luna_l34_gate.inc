/* SPDX-License-Identifier: GPL-2.0-only */
/* Only the master bit and GPON installation inhibit share this short lock.
 * Table ownership and cleanup remain under the existing sleeping mutex. */
static int l34_lookup_set_locked(struct rtl9602c_l34 *l, bool enable)
{
	u32 value;

	if (enable && rtl9602c_l34_programming_blocked(l))
		return -EAGAIN;
	value = l34_rd(l, L34_GLB_CFG);
	l34_wr(l, L34_GLB_CFG, enable ? value | BIT(0) : value & ~BIT(0));
	value = l34_rd(l, L34_GLB_CFG);
	WRITE_ONCE(l->engine_on, !!(value & BIT(0)));
	return !!(value & BIT(0)) == enable ? 0 : -EIO;
}

static int l34_lookup_set(struct rtl9602c_l34 *l, bool enable)
{
	unsigned long flags;
	int ret;

	raw_spin_lock_irqsave(&l->lookup_lock, flags);
	ret = l34_lookup_set_locked(l, enable);
	raw_spin_unlock_irqrestore(&l->lookup_lock, flags);
	return ret;
}

/* Callable from the GPON FSM: no table mutex, work wait or allocation.
 * This closes new lookups, not packets already inside the hardware. */
int rtl9602c_l34_inhibit(struct rtl9602c_l34 *l)
{
	unsigned long flags;
	u32 value;
	int ret = 0;

	raw_spin_lock_irqsave(&l->lookup_lock, flags);
	WRITE_ONCE(l->inhibited, true);
	if (l->ready) {
		value = l34_rd(l, L34_GLB_CFG);
		l34_wr(l, L34_GLB_CFG, value & ~BIT(0));
		value = l34_rd(l, L34_GLB_CFG);
		WRITE_ONCE(l->engine_on, !!(value & BIT(0)));
		if (value & BIT(0))
			ret = -EIO;
	}
	raw_spin_unlock_irqrestore(&l->lookup_lock, flags);
	return ret;
}

void rtl9602c_l34_allow(struct rtl9602c_l34 *l)
{
	unsigned long flags;

	raw_spin_lock_irqsave(&l->lookup_lock, flags);
	WRITE_ONCE(l->inhibited, false);
	raw_spin_unlock_irqrestore(&l->lookup_lock, flags);
}
