# SPDX-License-Identifier: GPL-2.0-only
# HG1 single-slot update. No bootloader, environment or factory write exists.
# Helpers are shared by preflight and the RAM stage; errors stop the caller.
HG1_SYS=/sys/class/mtd
HG1_DT=/sys/firmware/devicetree/base
HG1_DEV=/dev
HG1_PROC=/proc
HG1_PREFIX=sysupgrade-tenda_hg1
HG1_APK_WORLD=/etc/apk/world
HG1_ROM_APK_WORLD=/rom/etc/apk/world
HG1_ROM_ETC=/etc
HG1_LAYOUT=hg1-stock-single-v3
HG1_KERNEL_MAX=$((0x20a000))
HG1_ROOTFS_MAX=$((0x3e0000))
HG1_OVERLAY_OFFSET=$((0x660000))
HG1_OVERLAY_SIZE=$((0x1a0000))

hg1_layout_check() {
	local index=0 label offset size flags expected
	[ "$(tr '\000' '\n' < "$HG1_DT/compatible" | grep -x 'tenda,hg1')" = 'tenda,hg1' ] || return 1
	[ "$(tr -d '\000' < "$HG1_DT/firmware-layout")" = "$HG1_LAYOUT" ] || return 1
	[ "$(wc -l < "$HG1_PROC/mtd")" -eq 8 ] || return 1
	for expected in boot:0:262144 env:262144:8192 env2:270336:8192 config:278528:204800 \
		"k0:483328:$HG1_KERNEL_MAX" "r0:2621440:$HG1_ROOTFS_MAX" \
		"rootfs_data:$HG1_OVERLAY_OFFSET:$HG1_OVERLAY_SIZE"; do
		label=${expected%%:*}; expected=${expected#*:}; offset=${expected%%:*}; size=${expected#*:}
		[ "$(cat "$HG1_SYS/mtd$index/name")" = "$label" ] || return 1
		[ "$(cat "$HG1_SYS/mtd$index/size")" = "$size" ] || return 1
		[ "$(cat "$HG1_SYS/mtd$index/offset")" = "$offset" ] || return 1
		[ "$(cat "$HG1_SYS/mtd$index/erasesize")" = 4096 ] || return 1
		flags=$(cat "$HG1_SYS/mtd$index/flags") || return 1
		case "$flags" in ''|*[!0-9a-fA-Fx]*) return 1 ;; esac
		if [ "$index" -lt 4 ]; then
			[ $((flags & 1024)) -eq 0 ] || return 1
		else
			[ $((flags & 1024)) -eq 1024 ] || return 1
		fi
		index=$((index+1))
	done
}
hg1_member() { tar -xOf "$1" "$HG1_PREFIX/$2"; }
hg1_image_check() {
	local image="$1" listing expected sums hash name bytes limit actual
	[ -f "$image" ] || return 1
	bytes=$(wc -c < "$image")
	[ "$bytes" -gt 1024 ] && [ "$bytes" -le "$((HG1_KERNEL_MAX + HG1_ROOTFS_MAX + 90112))" ] || return 1
	listing=$(tar -tf "$image") || return 1
	expected=$(printf '%s\n' "$HG1_PREFIX/CONTROL" "$HG1_PREFIX/LAYOUT" "$HG1_PREFIX/SHA256SUMS" "$HG1_PREFIX/kernel" "$HG1_PREFIX/root")
	[ "$listing" = "$expected" ] || return 1
	[ "$(hg1_member "$image" CONTROL)" = BOARD=tenda_hg1 ] || return 1
	[ "$(hg1_member "$image" LAYOUT)" = "$HG1_LAYOUT" ] || return 1
	sums=$(hg1_member "$image" SHA256SUMS) || return 1
	[ "$(printf '%s\n' "$sums" | wc -l)" -eq 2 ] || return 1
	for name in kernel root; do
		hash=$(printf '%s\n' "$sums" | sed -n "s/^\([0-9a-f]\{64\}\)  $name\$/\1/p")
		[ "${#hash}" -eq 64 ] || return 1
		bytes=$(hg1_member "$image" "$name" | wc -c)
		case "$name" in kernel) limit=$HG1_KERNEL_MAX ;; root) limit=$HG1_ROOTFS_MAX ;; esac
		[ "$bytes" -ge 96 ] && [ "$bytes" -le "$limit" ] || return 1
		actual=$(hg1_member "$image" "$name" | sha256sum) || return 1
		[ "${actual%% *}" = "$hash" ] || return 1
	done
	[ "$(hg1_member "$image" kernel | head -c 4 | hexdump -v -e '1/1 "%02x"')" = 27051956 ] || return 1
	[ "$(hg1_member "$image" root | head -c 4 | hexdump -v -e '1/1 "%02x"')" = 68737173 ] || return 1
}
hg1_upgrade_check() {
	hg1_layout_check && hg1_image_check "$1"
}
hg1_upgrade_write() {
	local image="$1" name part bytes want got
	hg1_upgrade_check "$image" || return 1
	# Called only after OpenWrt's RAM pivot, never against mounted flash.
	grep -q ' /rom squashfs ' "$HG1_PROC/mounts" && return 1
	grep -q ' /overlay ' "$HG1_PROC/mounts" && return 1
	if [ -w /sys/module/luna_gpon/parameters/hg1_optics ]; then
		printf 'stop\n' > /sys/module/luna_gpon/parameters/hg1_optics || return 1
	fi
	if [ -n "$UPGRADE_BACKUP" ]; then
		hg1_config_mount hg1_config_stage_at "$image" "$UPGRADE_BACKUP" || {
			echo "Could not stage the configuration on rootfs_data. Firmware was left intact." >&2
			return 1
		}
	fi
	sync
	# Both payloads validated before any erase. Root first; kernel is last.
	for name in root kernel; do
		case "$name" in root) part=5 ;; kernel) part=4 ;; esac
		bytes=$(hg1_member "$image" "$name" | wc -c)
		want=$(hg1_member "$image" "$name" | sha256sum) || return 1
		hg1_member "$image" "$name" | mtd write - "$HG1_DEV/mtd$part" || return 1
		got=$(head -c "$bytes" "$HG1_DEV/mtd$part" | sha256sum) || return 1
		[ "${got%% *}" = "${want%% *}" ] || return 1
	done
	if [ -z "$UPGRADE_BACKUP" ]; then
		mtd erase "$HG1_DEV/mtd6" || return 1
		printf '\336\255\300\336' | mtd write - "$HG1_DEV/mtd6" || return 1
		[ "$(head -c 4 "$HG1_DEV/mtd6" | hexdump -v -e '1/1 "%02x"')" = deadc0de ] || return 1
	fi
	sync
}

hg1_upgrade_rescue() {
    echo "HG1 update failed. Automatic reboot cancelled; use the serial console for recovery." >&2
    # Remain in OpenWrt's RAM root. upgraded continues watchdog servicing.
    # Never return into generic do_stage2's unconditional success/reboot path.
    while :; do
        /bin/ash < /dev/console > /dev/console 2>&1
        sleep 1
    done
}
