# Diagnosing a warm optical restart

When the optical service stages the serial number on a running driver with the HG1 optics stopped, writing the same serial still retires the previous GPON data resources. A failed stage keeps its original errno. Read the following fields in `/proc/gpon_health` before retrying the service. They come from cached state, so the read does not consume any hardware counters.

```sh
grep '^identity_stage_' /proc/gpon_health
```

`identity_stage_first_phase` starts at `none`. The first failed attempt in an episode records a phase, the signed target Linux errno and the remaining ownership mask. Subsequent failed attempts preserve that record. A successful runtime stage sets `identity_stage_recovered` to 1 and leaves the failed phase available to read. The next failed episode replaces it. A fresh driver load starts with an empty record. A malformed serial, an active duplicate, an attempt to change an active serial, or a write during module shutdown does not change the record.

A failure in `optical-inhibit` covers the existing TX_DISABLE and upstream gate checks. The phases `quiesce-offload` and `quiesce-qos` report the accelerator and QoS cleanup that follows inhibition. `retire-offload` is the separate ownership check before retiring the primary data path. `queue-geometry` reports inconsistent queue ownership. `tx-idle-unavailable` indicates a missing DMA-idle callback. `tx-idle-data` and `tx-idle-control` distinguish the two DMA checks.

The diagnostic field `identity_stage_first_wait` reads `pre-submit` when an existing queue command remains busy, `post-submit` when the driver wrote its own command and timed out waiting for completion, and `none` for other failures. These values come from the two existing bounded polls. They add no register reads.

The phase `sid-disable` covers the SID-valid readback. The two private queues report `queue-drain-data` or `queue-drain-control`. The per-SID page counters report `sid-pages-data` or `sid-pages-control`. A page-count error of `-145` indicates that the indirect access timed out. A result of `-11` indicates that the driver read a nonzero occupancy. Later phases cover scheduler membership (`queue-map`), upstream GEM stamp removal (`stamp-clear`, `stamp-readback`), downstream GEM cleanup (`downstream-cam`) and storing the validated parameter (`store-serial`).

`identity_stage_first_dirty` is the decimal sum of the obligations that remained when the first failure returned. The allocation contributes 1, the queue pair 2, the downstream GEM entry 4, the SID enable state 8 and the upstream stamp 16. For example, a synthetic `queue-drain-control` timeout may show errno `-145`, mask `23` and recovered `0`. The serial staging polls retain their original bounds. The administrative stop can now retire private queues earlier. The diagnostic records no serial, PLOAM password, keys, GEM identifiers, register values or traffic.

The `test_service_pool.py` suite exercises the runtime serial setter with failures in all 18 phases on three queue geometries. Each case introduces a second, different error, checks that the first record survives, then retries successfully and checks that the unrelated service still owns its original resources. The tests run natively and on big-endian MIPS with simulated hardware. Identifying the physical timeout requires a new occurrence with the instrumented module loaded.
