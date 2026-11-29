# Panel package compatibility

The two signed copper-port firmware profiles pin Linux 6.18.63 to OpenWrt kernel ABI `4867ece53b734eaaf61585b9cb47f3f4`. Enabling the shared panel driver changes the configured ABI to `d4749ed303dfa4cc408c268969ab1f88`. On fresh copies of both SquashFS images, the ordinary offline APK installer rejected a signed preliminary optical package requiring the new ABI. The installed package database and the requested package list remained byte-for-byte identical in both cases.

The upgrade test used the scripts shipped in each profile with a synthetic NOR and overlay. A saved UCI setting survived. The scripts rejected backup entries for the old optical module, the APK database and the requested package list. They recorded additional package names in `/etc/backup/apk-world.before-upgrade` for later reinstallation from the matching feed. The new image supplies its own built-in package set.

These checks cover the native package resolver and simulated upgrade handling. The two receipts preserve the inputs and outcomes. Physical NOR and panel operation require a board test.
