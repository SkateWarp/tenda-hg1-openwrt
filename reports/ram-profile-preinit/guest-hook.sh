trial_profile_stage() {
    grep -q ' / overlay rw' /proc/mounts || return 1
    local base=/tmp/r21-trial
    (umask 077 && mkdir -p "$base/conf" "$base/delta") || return 1
    cp /etc/config/gpon "$base/conf/gpon" || return 1
    sha256sum /etc/config/gpon | cut -d' ' -f1 >"$base/prior" || return 1
    uci -q -c "$base/conf" -P "$base/delta" set gpon.identity.omcc_version=134 || return 1
    uci -q -c "$base/conf" -P "$base/delta" export gpon > "$base/export" || return 1
    sed '/^package /d' "$base/export" > "$base/conf/gpon" || return 1
    test "$(uci -q -c "$base/conf" get gpon.identity.omcc_version)" = 134 || return 1
    mount -o bind "$base/conf/gpon" /etc/config/gpon || return 1
    test "$(uci -q get gpon.identity.omcc_version)" = 134 || return 1
}

trial_profile_guard() {
    if trial_profile_stage; then
        echo TRIAL_PRE_PROCD_OK >/dev/console
        return
    fi
    echo TRIAL_PROFILE_HELD >/dev/console
    while :; do sleep 10; done
}
boot_hook_add preinit_mount_root trial_profile_guard
