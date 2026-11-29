/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Permanent process-context shutdown. Service stop/recovery never enters here. */
static DEFINE_MUTEX(luna_shutdown_lock);
static bool luna_shutdown_registered;
static bool luna_async_initialized;
static bool luna_shutdown_done;
static int luna_shutdown_error;

/* Keep only nodes actually created by this owner, including partial init. */
static struct proc_dir_entry *luna_status_nodes[17];
static unsigned int luna_status_node_count;

static void luna_status_create(const char *name, umode_t mode,
			       int (*show)(struct seq_file *, void *))
{
	struct proc_dir_entry *node;

	if (WARN_ON_ONCE(luna_status_node_count == ARRAY_SIZE(luna_status_nodes)))
		return;
	node = proc_create_single(name, mode, NULL, show);
	if (node)
		luna_status_nodes[luna_status_node_count++] = node;
}

static void luna_owner_query_create(void)
{
	struct proc_dir_entry *node;

	if (WARN_ON_ONCE(luna_status_node_count == ARRAY_SIZE(luna_status_nodes)))
		return;
	node = proc_create("gpon_upstream_owner", 0600, NULL, &luna_owner_ops);
	if (node)
		luna_status_nodes[luna_status_node_count++] = node;
}

static void luna_status_remove(void)
{
	while (luna_status_node_count) {
		struct proc_dir_entry **node = &luna_status_nodes[--luna_status_node_count];

		proc_remove(*node);
		*node = NULL;
	}
}

static int luna_shutdown_locked(void)
{
	int ret = 0, err;

	lockdep_assert_held(&luna_shutdown_lock);
	if (luna_shutdown_done)
		return luna_shutdown_error;

	mutex_lock(&bosa_lock);
	WRITE_ONCE(luna_stopping, true);
	if (luna_async_initialized) {
#ifdef CONFIG_LUNA_HG1_OPTICS
		if (luna_hg1)
			ret = hg1_optics_stop_locked(0);
#endif
		/* The established inhibition precedes tracked offload cleanup. */
		err = luna_quiesce_locked();
		ret = ret ?: err;
	}
	bosa_laser_up = 0;
	WRITE_ONCE(luna_driver_ready, false);
	luna_uni_apply_close();
	mutex_unlock(&bosa_lock);

	/* Constructor failure can precede INIT_WORK and timer_setup entirely. */
	if (luna_async_initialized) {
		timer_shutdown_sync(&gpon_fsm_timer);
		disable_work_sync(&gpon_cdr_reset_work);
		if (luna_gpon_irq_requested) {
			sw_field(SW_INTR_IMR, 10, 10, 0);
			gpon_wr(GPON_INTR_MASK, 0);
			disable_irq(luna_gpon_irq);
			/* No ISR can enqueue after this synchronization. */
			cancel_work_sync(&luna_ds_ploam_work);
			free_irq(luna_gpon_irq, NULL);
			luna_gpon_irq_requested = false;
			luna_gpon_irq = 0;
			WRITE_ONCE(luna_gpon_irq_parked, false);
		}
		/* A producer that passed its gate before inhibition can still queue
		 * after cancellation; terminal closure must reject that admission. */
		disable_work_sync(&luna_omci_work);
		disable_delayed_work_sync(&gpon_optical_work);
		hg1_huawei_shutdown();
		disable_delayed_work_sync(&luna_uni_apply_work);
		disable_delayed_work_sync(&o5loss_work);
	}
	luna_shutdown_error = ret;
	luna_shutdown_done = true;
	pr_info("luna-gpon: terminal shutdown result=%d\n", ret);
	return ret;
}

/* No caller may hold a NIC/model spinlock, RTNL, or bosa_lock here. */
int luna_gpon_shutdown(void)
{
	int ret;

	mutex_lock(&luna_shutdown_lock);
	ret = luna_shutdown_locked();
	mutex_unlock(&luna_shutdown_lock);
	return ret;
}
EXPORT_SYMBOL(luna_gpon_shutdown);

static int luna_shutdown_notify(struct notifier_block *nb, unsigned long event,
				void *unused)
{
	if (event == SYS_RESTART || event == SYS_HALT || event == SYS_POWER_OFF)
		luna_gpon_shutdown();
	return NOTIFY_DONE;
}

static struct notifier_block luna_shutdown_notifier = {
	.notifier_call = luna_shutdown_notify,
};

static int __init luna_shutdown_register(void)
{
	int ret;

	lockdep_assert_held(&luna_shutdown_lock);
	ret = register_reboot_notifier(&luna_shutdown_notifier);
	if (!ret)
		luna_shutdown_registered = true;
	return ret;
}

static void luna_shutdown_unregister(void)
{
	/* Unregister outside the lifecycle mutex: a running callback needs it. */
	if (luna_shutdown_registered) {
		unregister_reboot_notifier(&luna_shutdown_notifier);
		luna_shutdown_registered = false;
	}
}

static void luna_release_locked(void)
{
	lockdep_assert_held(&luna_shutdown_lock);
	if (luna_async_initialized) {
		luna_shutdown_locked();
	} else {
		/* No timer or optical worker exists yet; use only established holds. */
		mutex_lock(&bosa_lock);
		WRITE_ONCE(luna_driver_ready, false);
		if (gpon_base && swcore_base && ponip_base)
			luna_close_upstream();
		luna_gpio_drive(laser_tx_dis, true, "TX_DISABLE init rollback");
		if (luna_hg1)
			luna_gpio_drive(laser_tx_pwr, true, "HG1 TX power init rollback");
		bosa_laser_up = 0;
		mutex_unlock(&bosa_lock);
	}
	/* Removal drains readers before the corresponding register maps go away. */
	gpon_led_sysfs_exit();
	luna_mib_exit();
#ifdef CONFIG_LUNA_HG1_OPTICS
	proc_remove(hg1_optics_proc);
	hg1_optics_proc = NULL;
#endif
	if (luna_hg1)
		luna_dis_unregister();
	proc_remove(luna_health_proc);
	luna_health_proc = NULL;
	luna_status_remove();
	luna_mon_unregister();
	if (ponip_base)
		iounmap(ponip_base);
	if (swcore_base)
		iounmap(swcore_base);
	if (gpon_base)
		iounmap(gpon_base);
	ponip_base = swcore_base = gpon_base = NULL;
	luna_laser_gpio_put();
}

static int __init rtl9602c_gpon_construct(void);

static int __init rtl9602c_gpon_init(void)
{
	int ret;

	/* A reboot callback cannot observe a half-constructed optical owner. */
	mutex_lock(&luna_shutdown_lock);
	ret = rtl9602c_gpon_construct();
	if (ret)
		luna_release_locked();
	mutex_unlock(&luna_shutdown_lock);
	if (ret)
		luna_shutdown_unregister();
	return ret;
}
