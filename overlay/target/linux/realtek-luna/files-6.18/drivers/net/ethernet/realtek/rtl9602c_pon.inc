/* SPDX-License-Identifier: GPL-2.0-or-later */

#if IS_MODULE(CONFIG_LUNA_GPON)
static DEFINE_MUTEX(rtl9602c_pon_lock);
static const struct luna_gpon_nic_ops *rtl9602c_pon_ops;
static struct rtl9602c_eth *rtl9602c_pon_nic;
static bool rtl9602c_pon_terminal;

static const struct luna_gpon_nic_ops *rtl9602c_pon_get(void)
{
	return smp_load_acquire(&rtl9602c_pon_ops);
}

#define rtl9602c_pon_call(fn, absent, ...)				\
	({								\
		const struct luna_gpon_nic_ops *ops = rtl9602c_pon_get();	\
		ops ? ops->fn(__VA_ARGS__) : (absent);			\
	})
#define rtl9602c_pon_notify(fn, ...)					\
	do {								\
		const struct luna_gpon_nic_ops *ops = rtl9602c_pon_get();	\
		if (ops)						\
			ops->fn(__VA_ARGS__);				\
	} while (0)
#else
#define rtl9602c_pon_call(fn, absent, ...) fn(__VA_ARGS__)
#define rtl9602c_pon_notify(fn, ...) fn(__VA_ARGS__)
#endif

static bool rtl9602c_pon_present(void)
{
#if IS_MODULE(CONFIG_LUNA_GPON)
	return rtl9602c_pon_get() != NULL;
#else
	return true;
#endif
}

static int rtl9602c_nic_reset_begin(void)
{
	int err;

#if IS_MODULE(CONFIG_LUNA_GPON)
	mutex_lock(&rtl9602c_pon_lock);
	if (rtl9602c_pon_terminal) {
		mutex_unlock(&rtl9602c_pon_lock);
		return -ESHUTDOWN;
	}
#endif
	err = rtl9602c_pon_call(luna_gpon_nic_reset_begin, 0);
#if IS_MODULE(CONFIG_LUNA_GPON)
	if (err)
		mutex_unlock(&rtl9602c_pon_lock);
#endif
	return err;
}

static void rtl9602c_nic_reset_done(bool started)
{
	if (started)
		rtl9602c_pon_notify(luna_gpon_nic_reset_end);
	else
		rtl9602c_pon_notify(luna_gpon_nic_reset_abort);
#if IS_MODULE(CONFIG_LUNA_GPON)
	mutex_unlock(&rtl9602c_pon_lock);
#endif
}

static int rtl9602c_nic_shutdown_pon(void)
{
	int err;

#if IS_MODULE(CONFIG_LUNA_GPON)
	mutex_lock(&rtl9602c_pon_lock);
	rtl9602c_pon_terminal = true;
#endif
	err = rtl9602c_pon_call(luna_gpon_shutdown, 0);
#if IS_MODULE(CONFIG_LUNA_GPON)
	mutex_unlock(&rtl9602c_pon_lock);
#endif
	return err;
}
