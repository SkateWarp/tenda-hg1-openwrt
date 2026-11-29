# SPDX-License-Identifier: GPL-2.0-only
# A committed backup in rootfs_data survives retirement of the previous upper.
# Only the target firmware may consume it, before fstools mounts overlayfs.

hg1_config_archive_check() (
	local archive="$1" lists
	[ -s "$archive" ] && gzip -t "$archive" || return 1
	lists=$(mktemp -d /tmp/hg1-config-list.XXXXXX) || return 1
	trap 'rm -rf "$lists"' EXIT
	LC_ALL=C tar -tzf "$archive" > "$lists/names" || return 1
	LC_ALL=C tar -tvzf "$archive" > "$lists/verbose" || return 1
	# An archive may restore a symlink, but cannot also write through it.
	# The active APK database and kernel modules come from the new image.
	LC_ALL=C awk '
		function clean(path) {
			sub(/^(\.\/)+/, "", path)
			sub(/\/$/, "", path)
			return path
		}
		function valid(path) {
			return path !~ /(^\/|\/\/|(^|\/)\.\.?($|\/)|[[:cntrl:]])/
		}
		FILENAME == ARGV[1] { names[++count] = $0; next }
		{
			raw = names[FNR]
			path = clean(raw)
			kind = substr($0, 1, 1)
			entry = $0
			if (!sub(/^[^ ]+ +[^ ]+ +[0-9]+ +[0-9-]+ +[0-9:]+ /, "", entry))
				exit 1
			if (FNR > count || !valid(path) || path in types)
				exit 1
			if (path ~ /^(lib\/(apk|modules)|usr\/lib\/opkg|etc\/apk\/world|sysupgrade\.tgz|tmp\/sysupgrade\.tar)(\/|$)/)
				exit 1
			if (path ~ /^(lib|usr|usr\/lib|etc|etc\/(apk|backup|uci-defaults)|tmp)$/ && kind != "d")
				exit 1
			if (path ~ /^etc\/uci-defaults\/99-hg1-kept-(network|firewall|system)\// ||
			    (path ~ /^etc\/uci-defaults\/99-hg1-kept-(network|firewall|system)$/ && kind != "-"))
				exit 1
			if (kind == "-" && entry == raw) {
				types[path] = "-"
			} else if (kind == "d" && entry == raw) {
				types[path] = "d"
			} else if (kind == "l" && index(entry, raw " -> ") == 1) {
				types[path] = "l"
			} else if (kind == "-" && index(entry, raw " -> ") == 1) {
				target = clean(substr(entry, length(raw) + 5))
				if (!valid(target) || types[target] != "-")
					exit 1
				types[path] = "-"
			} else {
				exit 1
			}
			seen++
		}
		END {
			if (seen != count)
				exit 1
			for (path in types) {
				parent = path
				while (sub(/\/[^\/]+$/, "", parent))
					if ((parent in types) && types[parent] != "d")
						exit 1
			}
		}
	' "$lists/names" "$lists/verbose"
)

hg1_config_mount() {
	local action="$1" mountpoint ret=0
	shift
	mountpoint=$(mktemp -d /tmp/hg1-config-mount.XXXXXX) || return 1
	if mount -t jffs2 -o noatime "$HG1_DEV/mtdblock6" "$mountpoint"; then
		"$action" "$mountpoint" "$@" || ret=$?
		umount "$mountpoint" || ret=1
	else
		ret=1
	fi
	rmdir "$mountpoint" || ret=1
	return "$ret"
}

hg1_config_stage_at() (
	local volume="$1" image="$2" archive="$3" journal part size sum published=
	journal="$volume/.hg1-config"
	umask 077
	if [ -n "$archive" ]; then
		hg1_config_archive_check "$archive" || return 1
	fi
	rm -rf "$journal" && mkdir "$journal" || return 1
	trap '[ -n "$published" ] || rm -rf "$journal"' EXIT
	if [ -n "$archive" ]; then
		mkdir "$journal/probe" && cp "$archive" "$journal/config.tgz" || return 1
		# Check space for extraction while the previous upper is intact.
		tar -xzf "$journal/config.tgz" -C "$journal/probe" || return 1
		rm -rf "$journal/probe" || return 1
		awk 'FILENAME == ARGV[1] { defaults[$0]; next } NF && !($0 in defaults)' \
			"$HG1_ROM_APK_WORLD" "$HG1_APK_WORLD" > "$journal/world" || return 1
	else
		# An empty tar and package list reset the upper on the target boot.
		# Keep unit-local records stored outside the upper, including GPON DIS.
		dd if=/dev/zero of="$journal/empty.tar" bs=1024 count=1 2>/dev/null &&
			gzip < "$journal/empty.tar" > "$journal/config.tgz" &&
			rm "$journal/empty.tar" && : > "$journal/world" || return 1
	fi
	for part in kernel root; do
		size=$(hg1_member "$image" "$part" | wc -c)
		sum=$(hg1_member "$image" "$part" | sha256sum) || return 1
		printf '%s %s\n' "${sum%% *}" "$size" >> "$journal/target" || return 1
	done
	sha256sum < "$journal/config.tgz" > "$journal/config.sha256" || return 1
	sha256sum < "$journal/world" > "$journal/world.sha256" || return 1
	sync
	[ -z "$archive" ] || cmp -s "$archive" "$journal/config.tgz" || return 1
	# Publish the completed transaction last. A partial prepare is ignored.
	mv "$journal/target" "$journal/ready" || return 1
	sync
	published=1
)

hg1_config_match() {
	local file="$1" size="$2" sum="$3" actual
	actual=$(head -c "$size" "$file" | sha256sum) || return 1
	[ "${actual%% *}" = "$sum" ]
}

hg1_config_check_digest() {
	local got
	got=$(sha256sum < "$1") || return 1
	[ "$got" = "$(cat "$2")" ]
}

hg1_config_restore_at() (
	local volume="$1" kernel="$2" root="$3" journal upper name
	local kernel_sum kernel_size root_sum root_size extra
	journal="$volume/.hg1-config"
	upper="$volume/upper"
	[ -f "$journal/ready" ] || return 0
	{
		read -r kernel_sum kernel_size extra && [ -z "$extra" ] &&
		read -r root_sum root_size extra && [ -z "$extra" ] &&
		! read -r extra && [ -z "$extra" ]
	} < "$journal/ready" || return 1
	for name in "$kernel_sum" "$root_sum"; do
		[ "${#name}" -eq 64 ] || return 1
		case "$name" in *[!0-9a-f]*) return 1 ;; esac
	done
	for name in "$kernel_size" "$root_size"; do
		case "$name" in ""|*[!0-9]*|0*) return 1 ;; esac
		[ "${#name}" -le 7 ] || return 1
	done
	[ "$kernel_size" -le "$HG1_KERNEL_MAX" ] && [ "$root_size" -le "$HG1_ROOTFS_MAX" ] || return 1
	hg1_config_match "$kernel" "$kernel_size" "$kernel_sum" || return 0
	hg1_config_match "$root" "$root_size" "$root_sum" || return 0
	hg1_config_check_digest "$journal/config.tgz" "$journal/config.sha256" &&
		hg1_config_check_digest "$journal/world" "$journal/world.sha256" || return 1
	hg1_config_archive_check "$journal/config.tgz" || return 1

	# This JFFS2 is mounted by itself. The saved archive stays separate from
	# the upper during removal, restore and any reboot that interrupts them.
	rm -rf "$upper" "$volume/work" && mkdir -m 0755 "$upper" || return 1
	tar -xzf "$journal/config.tgz" -C "$upper" || return 1
	# The new image runs uci-defaults after mounting this upper. Mark which
	# settings came from the backup so board defaults only fill unsaved ones.
	# OpenWrt removes these empty defaults after committing the entire batch.
	for name in network firewall system; do
		rm -f "$upper/etc/uci-defaults/99-hg1-kept-$name" || return 1
		[ -L "$upper/etc/config" ] || [ -L "$upper/etc/config/$name" ] ||
			[ -f "$upper/etc/config/$name" ] || continue
		mkdir -p "$upper/etc/uci-defaults" &&
			: > "$upper/etc/uci-defaults/99-hg1-kept-$name" || return 1
	done
	# Restore old accounts and append system accounts introduced by the image.
	for name in passwd group shadow; do
		[ -f "$upper/etc/$name" ] && [ ! -L "$upper/etc/$name" ] || continue
		awk -F: 'FILENAME == ARGV[1] { saved[$1]; next } NF && !($1 in saved)' \
			"$upper/etc/$name" "$HG1_ROM_ETC/$name" > "$journal/accounts" &&
			cat "$journal/accounts" >> "$upper/etc/$name" || return 1
	done
	if [ -s "$journal/world" ]; then
		[ ! -L "$upper/etc" ] && [ ! -L "$upper/etc/backup" ] || return 1
		mkdir -p "$upper/etc/backup" &&
			rm -f "$upper/etc/backup/apk-world.before-upgrade" &&
			cp "$journal/world" "$upper/etc/backup/apk-world.before-upgrade" || return 1
	fi
	# fstools clears an uninitialized upper on mount. Publish FS_STATE_READY
	# before retiring the journal, including on the first boot of a fresh JFFS2.
	if [ "$(readlink "$volume/.fs_state")" != 2 ]; then
		ln -snf 2 "$volume/.fs_state" &&
			[ "$(readlink "$volume/.fs_state")" = 2 ] || return 1
	fi
	sync
	rm "$journal/ready" || return 1
	sync
	rm -rf "$journal"
)
