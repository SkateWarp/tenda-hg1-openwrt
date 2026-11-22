# Editing the local OMCI MIB

The `omci-mib` package adds a root CLI for managing the local OMCI profile. The profile is kept in `/etc/omci-mib.conf` on the writable configuration overlay. The init service loads it before optical provisioning, and sysupgrade includes it in configuration backups. Edits save the profile and load it into the running kernel when the MIB device is available. `omci-mib reload` applies edits saved directly to the file.

Identify a managed entity by its class and instance IDs in decimal or hexadecimal. Attribute numbers run from 1 through 16 in G.988 order. A scalar value uses its wire-format hexadecimal bytes, including the leading zeros. For a class the engine models, the reported field must have the expected width and type. A custom class can declare its own fields. The baseline responder can serve a scalar of up to 25 bytes, and Get Next reads tables in 29-byte fragments. The profile can hold 128 rules and a total of 16 KiB of field data.

`create` adds an instance to the local MIB. `set` writes a scalar and `table` writes a complete table as hex. Use a dash for an empty table. `delete` hides the named attribute or instance in the local view. `revert` removes the rule for the same key and exposes the underlying MIB again. `list` prints the persisted rules. `get` reads the effective bytes from the kernel and shows their source. Large tables can be read in pages by giving a byte offset after the attribute number.

`omci-mib dump` enumerates the kernel's declared and stored instances, locally created instances and concrete managed Huawei objects. Give a class to limit the view, for example `omci-mib dump 256` or `omci-mib dump 0x100`. Each instance reports its sources and known attribute mask. Scalars, complete retained tables and opaque stored bodies carry their bytes; masked fields, unavailable counter backends and tables that the engine only counts have explicit state labels. An opaque body can contain up to 32 retained bytes even though a baseline wire Get carries at most 25. Vendor wildcard addressing does not declare an instance inventory and is identified as excluded in the footer. A specific wildcard key can still be read with `get`.

The dump holds one device session across metadata, scalar reads and table captures. Controller replacement, a structural MIB change or a changed local profile invalidates that session and ends the command with an incomplete footer and a nonzero exit status. Each retained table is frozen before its pages are read, including a valid empty table. Scalar values are sampled over time; the footer reports the starting and ending value generations. Dropped MIB upload rows produce a truncated footer and a nonzero status. Missing values remain visible as unavailable and are counted separately from successfully read values. The dump command requires the additive kernel enumeration interface; existing profile and attribute commands retain their current layouts.

```sh
omci-mib create 4048 1
omci-mib set 4048 1 1 0015
omci-mib table 4048 1 2 000102030405
omci-mib get 4048 1 1
omci-mib get 4048 1 2 3
omci-mib delete 4048 1 1
omci-mib revert 4048 1 1
omci-mib delete 4048 1
```

An edit to an attribute of an absent instance is kept until the instance is created locally or provisioned by the OLT. A local instance deletion can be reverted without losing its saved attribute rules. The G.988 responder uses the effective view for Get, Get Next and MIB Upload. An upload uses the profile active when it began. The local profile survives an OMCI MIB Reset, and local edits leave the OLT transaction counter and response replay state alone.

Use LuCI under **GPON → Identity and optics** for the regular identity settings. This also stages values needed by PLOAM during activation. The CLI edits the OMCI view of a field. Custom managed entities and attributes use their supplied data as reported values. Configuration of GEM ownership, VLAN processing and other hardware functions follows the model used by the corresponding driver.

ME 268 attribute 5 points to the upstream traffic descriptor in ME 280. Its first two attributes express the committed rate (CIR) and peak rate (PIR) in bytes per second. Under G.988 a zero PIR selects the ONU's factory policy. On the HG1 an eligible upstream queue uses the maximum setting of its local PIR register for this case. The OLT independently determines upstream grants. [ITU-T G.988 (2022), Amendment 2, clauses 9.2.3 and 9.2.12](https://www.itu.int/rec/dologin_pub.asp?id=T-REC-G.988-202505-I%21Amd2%21PDF-E&lang=e&type=items)

Read the descriptor instance referenced by your service before editing it. For example, `omci-mib set 280 5 2 00000000` overrides the PIR of instance 5. With `omci-mib revert 280 5 2`, the queue again follows the most recent value provisioned by the OLT. The driver checks the configured CIR and PIR by reading the queue registers. To measure throughput, send traffic through the service. The two readings answer different questions.

See the [identity and response compatibility report](../../../reports/omci-response-compatibility-20261115/README.md) in the port repository for the observed field mappings and the archived ME 280 profile.
