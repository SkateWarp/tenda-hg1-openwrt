# SPDX-License-Identifier: GPL-2.0-only
HG1_RESET_PENDING=/overlay/.hg1-factory-reset
HG1_RESET_STATE=/overlay/.hg1-factory-reset-state
HG1_RESET_READY="$HG1_RESET_STATE/ready"
HG1_RESET_DEFAULTS=/tmp/.hg1-factory-reset-defaults

hg1_reset_storage() {
	local device
	device=$(sed -n 's/^mtd\([0-9][0-9]*\): .* "rootfs_data"$/\/dev\/mtdblock\1/p' /proc/mtd)
	[ -b "$device" ] &&
		awk -v dev="$device" '
			$1 == dev && $2 == "/overlay" && $3 == "jffs2" && $4 ~ /^rw(,|$)/ { upper = 1 }
			$2 == "/rom" && $3 == "squashfs" && $4 ~ /^ro(,|$)/ { lower = 1 }
			$2 == "/" && $3 == "overlay" && $4 ~ /^rw(,|$)/ { writable = 1 }
			END { exit !(upper && lower && writable) }
		' /proc/mounts
}

hg1_reset_idle() {
	[ ! -e /overlay/.hg1-config/ready ] &&
		[ ! -e /sysupgrade.tgz ] && [ ! -e /tmp/sysupgrade.tar ]
}

hg1_reset_boot_supported() {
	grep -Fq 'hg1_reset_finish' /etc/init.d/boot
}

hg1_reset_pending() {
	[ -d "$HG1_RESET_PENDING" ] && [ ! -L "$HG1_RESET_PENDING" ] ||
		{ [ -d "$HG1_RESET_STATE" ] && [ ! -L "$HG1_RESET_STATE" ] &&
		  [ ! -e "$HG1_RESET_READY" ] && [ ! -L "$HG1_RESET_READY" ]; }
}

hg1_reset_reserve() (
	local path="$1" temporary="$1.new"
	[ ! -L "$path" ] && [ ! -L "$temporary" ] || return 1
	umask 077
	trap 'rm -f "$temporary"' EXIT
	# Incompressible data gives OverlayFS room to recreate its work directory
	# when the reset request removes this file from JFFS2.
	dd if=/dev/urandom of="$temporary" bs=4096 count=8 2>/dev/null &&
		sync && mv -T "$temporary" "$path" && sync
)

hg1_reset_prepare() (
	local staging="$HG1_RESET_STATE.new"
	hg1_reset_storage && hg1_reset_idle || return 0
	[ ! -s "$HG1_RESET_READY" ] || return 0
	exec 9<>/lib/apk/db/lock || return 1
	flock -n -x 9 || return 0
	# An existing empty ready file comes from the earlier reset state format.
	if [ -d "$HG1_RESET_STATE" ] && [ ! -L "$HG1_RESET_STATE" ]; then
		[ ! -f "$HG1_RESET_READY" ] || [ -s "$HG1_RESET_READY" ] ||
			hg1_reset_reserve "$HG1_RESET_READY"
		return
	fi
	[ ! -e "$HG1_RESET_STATE" ] && [ ! -L "$HG1_RESET_STATE" ] || return 0
	[ ! -L "$staging" ] || return 1
	umask 077
	rm -rf "$staging" && mkdir "$staging" || return 1
	trap 'rm -rf "$staging"' EXIT
	# Publish the directory with its ready file already durable. An interrupted
	# first boot must never look like a reset requested by the user.
	hg1_reset_reserve "$staging/ready" && mv -T "$staging" "$HG1_RESET_STATE" && sync
)

hg1_reset_schedule() (
	if ! hg1_reset_storage || ! hg1_reset_idle; then
		echo 'Factory reset requires writable firmware storage and no pending firmware upgrade.' >&2
		return 1
	fi
	if ! hg1_reset_boot_supported; then
		echo 'Factory reset requires the matching firmware boot support.' >&2
		return 1
	fi
	exec 9<>/lib/apk/db/lock || return 1
	if ! flock -n -x 9; then
		echo 'Wait for the package manager to finish before resetting the configuration.' >&2
		return 1
	fi
	if ! hg1_reset_pending; then
		if [ -d "$HG1_RESET_STATE" ] && [ ! -L "$HG1_RESET_STATE" ]; then
			# JFFS2 reserves space for deletion when a new inode cannot fit.
			rm -f "$HG1_RESET_READY" || return 1
		else
			mkdir -m 0700 "$HG1_RESET_PENDING" || return 1
		fi
	fi
	sync
)

hg1_reset_path() {
	case "$1" in
		/etc/apk/world|/etc/apk/arch|/etc/modules.d/*|/etc/modules-boot.d/*) return 1 ;;
	esac
	printf '%s\n' "$1" | LC_ALL=C grep -Eq '^/etc/([A-Za-z0-9_.+-]+/)*[A-Za-z0-9_.+-]+$' &&
		case "$1/" in */./*|*/../*) return 1 ;; esac
}

hg1_reset_parent() {
	local path="${1%/*}"
	while [ -n "$path" ]; do
		[ ! -L "$path" ] || return 1
		path=${path%/*}
	done
}

hg1_reset_owners() {
	local root="$1" list
	for list in "$root"/lib/apk/packages/*.list; do
		[ -f "$list" ] || continue
		awk -v list="${list##*/}" '
			/^\/etc\/(config|uci-defaults|init.d)\// {
				sub(/\.list$/, "", list)
				print $0, list
			}
		' "$list" ||
			return 1
	done
}

hg1_reset_plan() {
	local work="$1" list path owner rom_owner defaults packaged service

	# Only packages still installed at the image version use its defaults.
	apk --network=no --cache=no list --installed --manifest > "$work/installed" &&
		apk --root /rom --network=no --cache=no list --installed --manifest > "$work/rom" &&
		awk 'FILENAME == ARGV[1] { version[$1] = $2; next }
			$1 in version && version[$1] == $2 { print $1 }
		' "$work/rom" "$work/installed" > "$work/matching" || return 1
	hg1_reset_owners '' > "$work/owners" && hg1_reset_owners /rom > "$work/rom-owners" || return 1

	for list in /lib/apk/packages/*.conffiles; do
		[ -f "$list" ] || continue
		owner=${list##*/}
		grep -Fxq "${owner%.conffiles}" "$work/matching" || continue
		while IFS= read -r path; do
			hg1_reset_path "$path" || continue
			[ ! -d "/rom$path" ] || continue
			# Preserve package-created users and groups, including numeric IDs.
			case "$path" in /etc/passwd|/etc/group|/etc/shadow) continue ;; esac
			printf '%s %s\n' "$path" "/rom$path"
		done < "$list"
	done > "$work/plan"

	for path in /etc/board.json /etc/dropbear /etc/ont/cert.pem /etc/ont/key.pem \
		/etc/config/* /etc/uci-defaults/* /rom/etc/uci-defaults/*; do
		[ -e "$path" ] || [ -L "$path" ] || continue
		path=${path#/rom}
		hg1_reset_path "$path" || continue
		owner=$(awk -v path="$path" '$1 == path { print $2; exit }' "$work/owners") || return 1
		rom_owner=$(awk -v path="$path" '$1 == path { print $2; exit }' "$work/rom-owners") || return 1
		if [ -e "/rom$path" ] && { [ -z "$rom_owner$owner" ] ||
			{ [ "$rom_owner" = "$owner" ] && grep -Fxq "$owner" "$work/matching"; }; }; then
			printf '%s %s\n' "$path" "/rom$path"
		elif [ -z "$owner" ]; then
			printf '%s -\n' "$path"
		fi
	done >> "$work/plan"

	for path in /rom/etc/rc.d/[SK][0-9][0-9]*; do
		[ -L "$path" ] || continue
		service=${path##*/}
		[ -x "/etc/init.d/${service#???}" ] || continue
		rom_owner=$(awk -v path="/etc/init.d/${service#???}" '$1 == path { print $2; exit }' \
			"$work/rom-owners") || return 1
		[ -z "$rom_owner" ] || grep -Fxq "$rom_owner" "$work/matching" || continue
		printf '%s %s\n' "${path#/rom}" "$path"
	done >> "$work/plan"

	# The installed package's own defaults take precedence over the original image.
	: > "$work/services" || return 1
	for defaults in /usr/share/hg1/factory-defaults/*; do
		[ -f "/lib/apk/packages/${defaults##*/}.list" ] || continue
		if [ -f "$defaults/services" ]; then
			cat "$defaults/services" >> "$work/services" || return 1
		fi
		[ -d "$defaults/etc" ] || continue
		find "$defaults/etc" -type f > "$work/files" || return 1
		while IFS= read -r packaged; do
			path=${packaged#"$defaults"}
			hg1_reset_path "$path" || return 1
			printf '%s %s\n' "$path" "$packaged"
		done < "$work/files"
	done >> "$work/plan"

	# Start with the original root password and lock other login passwords.
	[ -f /rom/etc/shadow ] && [ -f /etc/shadow ] || return 1
	awk -F: 'BEGIN { OFS = ":" }
		FILENAME == ARGV[1] { entries[$1] = $0; next }
		$1 in entries { print entries[$1]; next }
		{ $2 = "!"; print }
	' /rom/etc/shadow /etc/shadow > "$work/shadow" || return 1
	chmod 0600 "$work/shadow" || return 1
	printf '/etc/shadow %s\n' "$work/shadow" >> "$work/plan" || return 1

	awk '{ source[$1] = $2 } END { for (path in source) print path, source[path] }' \
		"$work/plan" > "$work/merged" &&
		LC_ALL=C sort "$work/merged" > "$work/sorted" || return 1

	# Reclaim space from discarded settings before restoring defaults on NOR.
	awk '$2 == "-"' "$work/sorted" > "$work/apply" &&
		awk '$2 != "-"' "$work/sorted" >> "$work/apply"
}

hg1_reset_restore() {
	local path="$1" source="$2" attrs expected
	if [ "$source" = - ] || { [ ! -e "$source" ] && [ ! -L "$source" ]; }; then
		rm -rf "$path"
		return
	fi
	if [ ! -L "$source" ] && [ ! -L "$path" ] && [ -f "$source" ] && [ -f "$path" ]; then
		attrs=$(stat -c '%a:%u:%g' "$path") && expected=$(stat -c '%a:%u:%g' "$source") || return 1
		if [ "$attrs" = "$expected" ] && cmp -s "$source" "$path"; then
			return 0
		fi
		if [ "$(stat -c '%h' "$path")" = 1 ]; then
			if [ "$attrs" = "$expected" ]; then
				cat "$source" > "$path"
			else
				cp -a "$source" "$path"
			fi
			return
		fi
	fi
	if [ -L "$source" ] && [ -L "$path" ] &&
	   [ "$(readlink "$path")" = "$(readlink "$source")" ]; then
		return 0
	fi
	rm -rf "$path" && mkdir -p "${path%/*}" && cp -a "$source" "$path"
}

hg1_reset_apply() (
	local work path source service target
	hg1_reset_storage && hg1_reset_idle && hg1_reset_boot_supported || return 1
	hg1_reset_pending || return 1
	umask 077
	work=$(mktemp -d /tmp/hg1-factory-reset.XXXXXX) || return 1
	trap 'rm -rf "$work"' EXIT
	hg1_reset_plan "$work" || return 1
	while read -r path source; do
		hg1_reset_parent "$path" || return 1
	done < "$work/apply"
	while IFS= read -r service; do
		case "$service" in ''|*[!a-zA-Z0-9_-]*) return 1 ;; esac
		[ -x "/etc/init.d/$service" ] || return 1
	done < "$work/services"
	# First-boot scripts are normally deleted after they run. Replay them
	# from RAM so restoring the settings does not first duplicate them on NOR.
	[ ! -L /etc/uci-defaults ] && mkdir -p /etc/uci-defaults || return 1
	rm -rf "$HG1_RESET_DEFAULTS" && mkdir -m 0700 "$HG1_RESET_DEFAULTS" || return 1
	for path in /etc/uci-defaults/*; do
		[ -f "$path" ] || [ -L "$path" ] || continue
		hg1_reset_path "$path" && cp -a "$path" "$HG1_RESET_DEFAULTS/" || return 1
	done
	while read -r path source; do
		case "$path" in
			/etc/uci-defaults/*) target="$HG1_RESET_DEFAULTS/${path##*/}" ;;
			*) target="$path" ;;
		esac
		hg1_reset_restore "$target" "$source" || return 1
	done < "$work/apply"
	while IFS= read -r service; do
		"/etc/init.d/$service" enabled || "/etc/init.d/$service" enable || return 1
	done < "$work/services"
	mount -o bind "$HG1_RESET_DEFAULTS" /etc/uci-defaults
)

hg1_reset_finish() {
	local path source
	hg1_reset_pending && [ -d "$HG1_RESET_DEFAULTS" ] || return 1
	umount /etc/uci-defaults || return 1
	# The normal boot script removes successful defaults from the RAM mount.
	# Preserve any that need retrying and consume the original copies.
	for path in /etc/uci-defaults/*; do
		[ -e "$path" ] || [ -L "$path" ] || continue
		hg1_reset_path "$path" || return 1
		source="$HG1_RESET_DEFAULTS/${path##*/}"
		[ -e "$source" ] || [ -L "$source" ] || rm -rf "$path" || return 1
	done
	for source in "$HG1_RESET_DEFAULTS"/*; do
		[ -e "$source" ] || [ -L "$source" ] || continue
		path="/etc/uci-defaults/${source##*/}"
		hg1_reset_path "$path" && hg1_reset_restore "$path" "$source" || return 1
	done
	sync || return 1
	rm -rf "$HG1_RESET_DEFAULTS" || return 1
	if [ -d "$HG1_RESET_STATE" ] && [ ! -L "$HG1_RESET_STATE" ]; then
		[ ! -L "$HG1_RESET_READY" ] || return 1
		[ -s "$HG1_RESET_READY" ] || hg1_reset_reserve "$HG1_RESET_READY" || return 1
	fi
	[ ! -d "$HG1_RESET_PENDING" ] || rmdir "$HG1_RESET_PENDING" || return 1
	sync
}

hg1_reset_recovery() {
	echo 'Factory settings could not be restored. Use the serial console to recover and reboot.' >&2
	# Keep services out of a partial configuration while the marker is pending.
	while :; do
		/bin/ash </dev/console >/dev/console 2>&1
		sleep 1
	done
}
