# SPDX-License-Identifier: GPL-2.0-or-later
# A short, printable OMCI software identifier from installed build metadata.
# Read data only: neither metadata file is sourced as shell code.
onu_software_id() {
	local id="$1" dirty=
	case "$id" in *-dirty) id=${id%-dirty}; dirty=+ ;; esac
	case "$id" in ''|*[!0-9a-fA-F]*) return 1 ;; esac
	[ "${#id}" -ge 7 ] && [ "${#id}" -le 64 ] || return 1
	printf 'OWRT-%.7s%s' "$id" "$dirty"
}

onu_software_version() {
	local id= extra= count file="${ONU_BUILD_ID:-/etc/build-id}"
	if [ -r "$file" ]; then
		read -r id extra < "$file" || :
		onu_software_id "$id" && return 0
	fi
	file="${ONU_OPENWRT_VERSION:-/etc/openwrt_version}"
	[ -r "$file" ] || return 1
	id= extra=
	read -r id extra < "$file" || :
	[ -z "$extra" ] || return 1
	case "$id" in r*-*) count=${id%%-*}; id=${id#*-} ;; *) return 1 ;; esac
	count=${count#r}
	case "$count" in ''|*[!0-9]*) return 1 ;; esac
	onu_software_id "$id"
}
