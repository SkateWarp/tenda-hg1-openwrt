/* SPDX-License-Identifier: GPL-2.0-only */
/* Kernel lock adapters for the actual binding publisher and reader. */
#ifdef HG1_RX_THREADS
#include <pthread.h>
#define DEFINE_SPINLOCK(name) pthread_mutex_t name = PTHREAD_MUTEX_INITIALIZER
#define spin_lock_irqsave(lock, flags) do { (flags) = 0; assert(!pthread_mutex_lock(lock)); } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(flags); assert(!pthread_mutex_unlock(lock)); } while (0)
#else
#define DEFINE_SPINLOCK(name) bool name
#define spin_lock_irqsave(lock, flags) do { (flags) = 0; assert(!*(lock)); *(lock) = true; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(flags); assert(*(lock)); *(lock) = false; } while (0)
#endif
#define EXPORT_SYMBOL(name)
#include "luna_rx_binding.h"
#include "luna_rx_binding.inc"

static void rx_binding_reset(void)
{
    luna_rx_epoch = 0;
    memset(luna_rx_version, 0, sizeof(luna_rx_version));
    memset(luna_rx_gem, 0, sizeof(luna_rx_gem));
    memset(luna_rx_valid, 0, sizeof(luna_rx_valid));
}

static inline bool rx_snapshot_now(unsigned int flow, struct luna_rx_binding *binding)
{
    return luna_gpon_rx_snapshot(flow, luna_gpon_rx_observe(), binding);
}
