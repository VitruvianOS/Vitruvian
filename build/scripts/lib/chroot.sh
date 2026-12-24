#!/bin/sh

qemu_inject() {
    _chroot_dir="$1"
    _target_arch="$2"
    if ! is_cross_build "$_target_arch"; then
        return 0
    fi
    _qemu_bin="$(find_qemu_user_binary "$_target_arch")"
    _qemu_name="$(basename "$_qemu_bin")"
    log_info "Cross-build detected: injecting $_qemu_name into chroot"
    sudo cp "$_qemu_bin" "$_chroot_dir/usr/bin/$_qemu_name"
    sudo chmod +x "$_chroot_dir/usr/bin/$_qemu_name"
    register_binfmt
}

qemu_eject() {
    _chroot_dir="$1"
    _target_arch="$2"
    if ! is_cross_build "$_target_arch"; then
        return 0
    fi
    _qemu_name="$(arch_to_qemu_user "$_target_arch")"
    sudo rm -f "$_chroot_dir/usr/bin/$_qemu_name" \
        "$_chroot_dir/usr/bin/${_qemu_name%-static}" 2>/dev/null || true
}

# Debian mirror for debootstrap/apt in the chroot; override with DEBIAN_MIRROR.
: "${DEBIAN_MIRROR:=http://deb.debian.org/debian/}"

# Debian suite for the chroot and board rootfs; VOS_BASE_SUITE=trixie
# selects the stable base.
: "${VOS_BASE_SUITE:=testing}"

# The V\OS apt source. The public key ships in the tree (and in
# vos-archive). The suite pairs the Debian base with the channel:
# VOS_CHANNEL=release gives trixie/testing, nightly (the default)
# stable-nightly/testing-nightly. VOS_REPO_SUITE overrides both.
vos_repo_source()
{
    _root="$1"
    : "${VOS_REPO_URL:=https://repo.v-os.dev}"
    : "${VOS_REPO_KEY:=$LIB_DIR/../../../data/keys/vitruvian-archive-keyring.asc}"
    case "${VOS_CHANNEL:=nightly}" in
        release) : "${VOS_REPO_SUITE:=$VOS_BASE_SUITE}" ;;
        nightly)
            case "$VOS_BASE_SUITE" in
                trixie) : "${VOS_REPO_SUITE:=stable-nightly}" ;;
                *) : "${VOS_REPO_SUITE:=$VOS_BASE_SUITE-nightly}" ;;
            esac ;;
        *) die "VOS_CHANNEL='$VOS_CHANNEL' is not release or nightly" ;;
    esac
    [ -f "$VOS_REPO_KEY" ] || die "V\\OS repo key not found: $VOS_REPO_KEY"
    sudo install -d -m 755 "$_root/usr/share/keyrings" \
        "$_root/etc/apt/sources.list.d"
    sudo install -m 644 "$VOS_REPO_KEY" \
        "$_root/usr/share/keyrings/vitruvian-archive-keyring.asc"
    sudo tee "$_root/etc/apt/sources.list.d/vitruvian.sources" >/dev/null <<VOSSRC
Types: deb
URIs: $VOS_REPO_URL
Suites: $VOS_REPO_SUITE
Components: main
Signed-By: /usr/share/keyrings/vitruvian-archive-keyring.asc
VOSSRC
    # The build makes its own vos packages: never take the dev ones from the
    # repo, whose published set may be mid-update. vos and vos-data stay
    # installable because the libraries we rebuild (libsdl3, libxcb) depend on
    # vos; the image installs the local vos debs over them with --reinstall.
    # Those rebuilt libraries must beat Debian here as vos-archive makes them
    # on an installed system. A blanket pin does not work: apt then cannot
    # satisfy the build's dependency set. Build time only: the image assembly
    # removes the pin file again (_common_chroot_setup).
    VOS_REPO_HOST="${VOS_REPO_URL#*://}"
    VOS_REPO_HOST="${VOS_REPO_HOST%%/*}"
    sudo install -d -m 755 "$_root/etc/apt/preferences.d"
    sudo tee "$_root/etc/apt/preferences.d/vos-own-build" >/dev/null <<VOSPIN
Package: vos-dev dh-vos
Pin: origin $VOS_REPO_HOST
Pin-Priority: -1

Package: libsdl3* libsdl2-* libxcb* xserver-* xvfb xnest xwayland qt6-gtk-platformtheme qt5-gtk-platformtheme gpu-viewer
Pin: origin $VOS_REPO_HOST
Pin-Priority: 990

Package: *
Pin: origin $VOS_REPO_HOST
Pin-Priority: 100
VOSPIN
    log_info "V\\OS repo enabled: $VOS_REPO_URL $VOS_REPO_SUITE"
}

# vos_localdeb_source ROOT DIR
# Makes the debs this build made (DIR inside ROOT) an apt source pinned at
# 1001, so every apt call resolves them over the repo and Debian, also offline
# and as dependencies. The image ships what this session will publish.
# Build time only: _common_chroot_setup removes it again.
vos_localdeb_source()
{
    _ld_root="$1"
    _ld_dir="$2"
    ls "$_ld_root$_ld_dir"/*.deb >/dev/null 2>&1 || return 0
    _ld_tmp="$(mktemp -d)"
    for _ld_deb in "$_ld_root$_ld_dir"/*.deb; do
        dpkg-deb -f "$_ld_deb" | sed "/^\s*$/d"
        printf 'Filename: ./%s\nSize: %s\nSHA256: %s\n\n' "${_ld_deb##*/}" \
            "$(stat -c %s "$_ld_deb")" "$(sha256sum "$_ld_deb" | cut -d' ' -f1)"
    done > "$_ld_tmp/Packages"
    {
        printf 'Origin: vos-local\nLabel: vos-local\nSuite: vos-local\nDate: %s\nSHA256:\n' \
            "$(LC_ALL=C date -Ru)"
        printf ' %s %s Packages\n' "$(sha256sum "$_ld_tmp/Packages" | cut -d' ' -f1)" \
            "$(stat -c %s "$_ld_tmp/Packages")"
    } > "$_ld_tmp/Release"
    sudo install -m 644 "$_ld_tmp/Packages" "$_ld_tmp/Release" "$_ld_root$_ld_dir/"
    rm -rf "$_ld_tmp"
    sudo install -d -m 755 "$_ld_root/etc/apt/sources.list.d" "$_ld_root/etc/apt/preferences.d"
    echo "deb [trusted=yes] file:$_ld_dir ./" \
        | sudo tee "$_ld_root/etc/apt/sources.list.d/vos-local.list" >/dev/null
    printf 'Package: *\nPin: release o=vos-local\nPin-Priority: 1001\n' \
        | sudo tee "$_ld_root/etc/apt/preferences.d/vos-local" >/dev/null
    sudo chroot "$_ld_root" apt-get update \
        -o Dir::Etc::sourcelist=sources.list.d/vos-local.list \
        -o Dir::Etc::sourceparts=- -o APT::Get::List-Cleanup=0 \
        || die "local deb source failed in $_ld_root"
    log_info "local debs pinned over the repo: $(ls "$_ld_root$_ld_dir"/*.deb | wc -l)"
}

# Persistent per-arch .deb cache shared across chroot regenerations.
chroot_cache_dir() {
    echo "$1/deb"
}

chroot_mount() {
    _chroot_dir="$1"
    [ -d "$_chroot_dir" ] || die "Chroot directory not found: $_chroot_dir"

    sudo mkdir -p "$_chroot_dir/proc" "$_chroot_dir/sys" "$_chroot_dir/dev"

    if ! mountpoint -q "$_chroot_dir/proc" 2>/dev/null; then
        sudo mount -t proc / "$_chroot_dir/proc"
    fi
    if ! mountpoint -q "$_chroot_dir/sys" 2>/dev/null; then
        sudo mount --rbind /sys "$_chroot_dir/sys"
        sudo mount --make-rslave "$_chroot_dir/sys"
    fi
    if ! mountpoint -q "$_chroot_dir/dev" 2>/dev/null; then
        sudo mount --rbind /dev "$_chroot_dir/dev"
        sudo mount --make-rslave "$_chroot_dir/dev"
    fi

    # Provision DNS so `apt update` inside the chroot can reach the mirrors.
    # -L dereferences the host's systemd-resolved stub symlink.
    sudo mkdir -p "$_chroot_dir/etc"
    sudo cp -L /etc/resolv.conf "$_chroot_dir/etc/resolv.conf"
}

# chroot_isolated ROOT CMD [ARGS...]
# Runs CMD chrooted into ROOT with its own network, hostname, IPC, PID and mount namespaces and a
# read-only /proc/sys and /sys, so maintainer scripts cannot touch the host. /dev stays the host's.
_CHROOT_ISOLATED_INNER='r="$1"; shift
ip link set lo up 2>/dev/null
mount -t proc proc "$r/proc" || exit 1
mount --bind "$r/proc/sys" "$r/proc/sys" || exit 1
mount -o remount,bind,ro "$r/proc/sys" || exit 1
if mountpoint -q "$r/sys"; then umount -R "$r/sys" || exit 1; fi
mount -t sysfs -o ro sysfs "$r/sys" || exit 1
exec chroot "$r" "$@"'

chroot_isolated() {
    _ci_root="$1"
    shift
    sudo mkdir -p "$_ci_root/proc" "$_ci_root/sys"
    sudo unshare --net --uts --ipc --pid --fork --mount --propagation private \
        /bin/sh -c "$_CHROOT_ISOLATED_INNER" sh "$_ci_root" "$@"
}

chroot_umount() {
    _chroot_dir="$1"
    [ -d "$_chroot_dir" ] || return 0

    sudo umount -l "$_chroot_dir/var/cache/apt/archives" 2>/dev/null || true
    sudo umount -l "$_chroot_dir/proc" 2>/dev/null || true
    sudo umount -l "$_chroot_dir/sys" 2>/dev/null || true
    #sudo umount -l "$_chroot_dir/dev/pts" 2>/dev/null || true
    sudo umount -l "$_chroot_dir/dev" 2>/dev/null || true
}

# create_iso purges the -dev packages from the chroot it squashes; put
# back whatever is missing before compiling. The .deb cache makes it an unpack.
chroot_restore_dev_packages() {
    _crd_basedir="$1"
    _crd_arch="$2"
    _crd_dir="$_crd_basedir/image_tree/chroot"
    [ -d "$_crd_dir" ] || return 0
    # Installed names plus what they provide (libfreetype6-dev is only provided).
    _crd_have="$(dpkg-query --admindir="$_crd_dir/var/lib/dpkg" -W \
        -f='${db:Status-Abbrev} ${Package},${Provides}\n' 2>/dev/null \
        | awk '$1 == "ii" { sub(/^ii +/, ""); n = split($0, a, ","); \
            for (i = 1; i <= n; i++) { sub(/^ +/, "", a[i]); sub(/ .*/, "", a[i]); \
            if (a[i] != "") print a[i] } }')"
    _crd_missing=""
    for _p in $(get_dev_packages "$_crd_arch"); do
        printf '%s\n' "$_crd_have" | grep -qx "$_p" || _crd_missing="$_crd_missing $_p"
    done
    [ -n "$_crd_missing" ] || return 0
    log_step "Reinstalling build packages:$_crd_missing"
    qemu_inject "$_crd_dir" "$_crd_arch"
    chroot_mount "$_crd_dir"
    chroot_mount_deb_cache "$_crd_dir" "$(chroot_cache_dir "$_crd_basedir")"
    sudo chroot "$_crd_dir" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 \
        apt-get install -y --download-only --no-install-recommends $_crd_missing \
        || die "build package download failed"
    chroot_isolated "$_crd_dir" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 \
        apt-get install -y --no-install-recommends $_crd_missing \
        || die "build package reinstall failed"
    chroot_umount "$_crd_dir"
    qemu_eject "$_crd_dir" "$_crd_arch"
}

# Bind the persistent .deb cache into the chroot. Idempotent.
chroot_mount_deb_cache() {
    _chroot_dir="$1"
    _cache_dir="$2"
    sudo mkdir -p "$_cache_dir/archives/partial"
    sudo mkdir -p "$_chroot_dir/var/cache/apt/archives"
    if ! mountpoint -q "$_chroot_dir/var/cache/apt/archives" 2>/dev/null; then
        sudo mount --bind "$_cache_dir/archives" \
            "$_chroot_dir/var/cache/apt/archives"
    fi
    # Keep downloaded .debs (default drops them after install), via a drop-in config.
    sudo mkdir -p "$_chroot_dir/etc/apt/apt.conf.d"
    echo 'Binary::apt::APT::Keep-Downloaded-Packages "true";' \
        | sudo tee "$_chroot_dir/etc/apt/apt.conf.d/99-keep-debs" >/dev/null
    cat <<'EOF' | sudo tee "$_chroot_dir/etc/apt/apt.conf.d/90-vos-gzip-indexes" >/dev/null
Acquire::GzipIndexes "true";
Acquire::CompressionTypes::Order { "gz"; };
EOF
}

chroot_create() {
    _basedir="$1"
    _arch="$2"
    _deb_arch="$(arch_to_deb "$_arch")"
    _chroot_dir="$_basedir/image_tree/chroot"

    if [ -d "$_chroot_dir" ]; then
        die "A chroot already exists at $_chroot_dir. Run bake.sh --regenerate-chroot to recreate it."
    fi

    mkdir -p "$_basedir/image_tree"

    _cache_dir="$(chroot_cache_dir "$_basedir")"
    _debootstrap_cache="$_cache_dir/debootstrap"
    sudo mkdir -p "$_debootstrap_cache" "$_cache_dir/archives/partial"
    log_info "Using package cache: $_cache_dir (mirror: $DEBIAN_MIRROR)"

    if is_cross_build "$_arch"; then
        log_step "Bootstrapping Debian $VOS_BASE_SUITE ($_deb_arch) [foreign]..."
        sudo debootstrap --arch="$_deb_arch" --variant=minbase --include=ca-certificates --foreign \
            --cache-dir="$_debootstrap_cache" \
            "$VOS_BASE_SUITE" "$_chroot_dir" "$DEBIAN_MIRROR"
        qemu_inject "$_chroot_dir" "$_arch"
    else
        log_step "Bootstrapping Debian $VOS_BASE_SUITE ($_deb_arch)..."
        sudo debootstrap --arch="$_deb_arch" --variant=minbase --include=ca-certificates \
            --cache-dir="$_debootstrap_cache" \
            "$VOS_BASE_SUITE" "$_chroot_dir" "$DEBIAN_MIRROR"
    fi

    trap 'chroot_umount "$_chroot_dir"' EXIT
    chroot_mount "$_chroot_dir"
    chroot_mount_deb_cache "$_chroot_dir" "$_cache_dir"

    # Pin apt to the debootstrap mirror.
    : "${DEBIAN_SECURITY_MIRROR:=http://security.debian.org/debian-security}"
    sudo tee "$_chroot_dir/etc/apt/sources.list" >/dev/null <<EOF
deb $DEBIAN_MIRROR $VOS_BASE_SUITE main contrib non-free non-free-firmware
deb $DEBIAN_MIRROR $VOS_BASE_SUITE-updates main contrib non-free non-free-firmware
deb $DEBIAN_SECURITY_MIRROR $VOS_BASE_SUITE-security main contrib non-free non-free-firmware
EOF

    vos_repo_source "$_chroot_dir"

    log_step "Verifying mount points before second-stage..."
    log_info "Checking proc: mountpoint=$(mountpoint -q "$_chroot_dir/proc" 2>/dev/null && echo yes || echo no), stat=$([ -f "$_chroot_dir/proc/1/stat" ] && echo exists || echo missing)"
    if mountpoint -q "$_chroot_dir/proc" 2>/dev/null; then
        log_info "proc mounted"
    elif [ -f "$_chroot_dir/proc/1/stat" ]; then
        log_info "proc accessible"
    else
        die "proc mount failed - cannot proceed with second-stage"
    fi
    mountpoint -q "$_chroot_dir/sys" || die "sys mount failed"
    mountpoint -q "$_chroot_dir/dev" || die "dev mount failed"

    if is_cross_build "$_arch"; then
        # Second stage unpacks from /var/cache/apt/archives, bound to $_cache_dir/archives.
        sudo sh -c 'cp -n "$1"/*.deb "$2"/ 2>/dev/null || true' _ \
            "$_debootstrap_cache" "$_cache_dir/archives"
        log_step "Running debootstrap second stage..."
        chroot_isolated "$_chroot_dir" /debootstrap/debootstrap --second-stage
        log_step "Re-mounting after second-stage..."
        chroot_mount "$_chroot_dir"
    fi

    log_step "Verifying mount points after second-stage..."
    if mountpoint -q "$_chroot_dir/proc" 2>/dev/null; then
        log_info "proc mounted"
    elif [ -f "$_chroot_dir/proc/1/stat" ]; then
        log_info "proc accessible"
    else
        log_warn "proc mount may have failed - continuing anyway"
    fi

    log_step "Creating essential directories..."
    sudo mkdir -p "$_chroot_dir/dev"
    sudo mkdir -p "$_chroot_dir/proc"
    sudo mkdir -p "$_chroot_dir/sys"
    sudo mkdir -p "$_chroot_dir/run"
    sudo mkdir -p "$_chroot_dir/tmp"
    for _d in dev/hugepages dev/mqueue run/lock \
              sys/kernel/debug sys/kernel/tracing \
              sys/fs/fuse/connections sys/kernel/config; do
        sudo mkdir -p "$_chroot_dir/$_d"
    done

    _base_pkgs="$(get_base_packages "$_arch")"
    _dev_pkgs="$(get_dev_packages "$_arch")"

    log_step "Installing packages..."
    # Skip dpkg fsyncs on a throwaway chroot; opt-in.
    if [ "${VOS_UNSAFE_IO:-0}" = 1 ]; then
        sudo install -d -m 755 "$_chroot_dir/etc/dpkg/dpkg.cfg.d"
        printf 'force-unsafe-io\n' \
          | sudo tee "$_chroot_dir/etc/dpkg/dpkg.cfg.d/vos-build-unsafe-io" >/dev/null
    fi
    # One UTF-8 locale per shipped catalog language (zh_Hans/zh_Hant map to zh_CN/zh_TW).
    _vos_locale_gen='en_US.UTF-8 UTF-8\nen_CA.UTF-8 UTF-8\nen_GB.UTF-8 UTF-8\nbe_BY.UTF-8 UTF-8\nca_ES.UTF-8 UTF-8\ncs_CZ.UTF-8 UTF-8\nda_DK.UTF-8 UTF-8\nde_DE.UTF-8 UTF-8\nel_GR.UTF-8 UTF-8\nes_ES.UTF-8 UTF-8\nfi_FI.UTF-8 UTF-8\nfr_FR.UTF-8 UTF-8\nhr_HR.UTF-8 UTF-8\nhu_HU.UTF-8 UTF-8\nid_ID.UTF-8 UTF-8\nit_IT.UTF-8 UTF-8\nja_JP.UTF-8 UTF-8\nko_KR.UTF-8 UTF-8\nlt_LT.UTF-8 UTF-8\nnb_NO.UTF-8 UTF-8\nnl_NL.UTF-8 UTF-8\npl_PL.UTF-8 UTF-8\npt_BR.UTF-8 UTF-8\npt_PT.UTF-8 UTF-8\nro_RO.UTF-8 UTF-8\nru_RU.UTF-8 UTF-8\nsk_SK.UTF-8 UTF-8\nsv_SE.UTF-8 UTF-8\nth_TH.UTF-8 UTF-8\ntr_TR.UTF-8 UTF-8\nuk_UA.UTF-8 UTF-8\nzh_CN.UTF-8 UTF-8\nzh_HK.UTF-8 UTF-8\nzh_SG.UTF-8 UTF-8\nzh_TW.UTF-8 UTF-8\neo UTF-8\nfur_IT UTF-8\n'
    # Download with the network, install isolated: cups-pdf's postinst ran lpadmin against the host's cupsd.
    sudo chroot "$_chroot_dir" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "\
echo 'vitruvian' > /etc/hostname && \
apt-get update -o Acquire::Retries=5 --error-on=any && apt install -y --download-only --no-install-recommends $_base_pkgs $_dev_pkgs \$DEBUG_PACKAGES"
    if [ "${VOS_NATIVE_UNPACK:-0}" = 1 ]; then
        # Unpack with the host dpkg (no emulation); configure stays in-chroot.
        # Any refusal falls back to the emulated apt transaction.
        _native_ok=0
        if native_pkg_unpack "$_chroot_dir" \
           && chroot_isolated "$_chroot_dir" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "\
dpkg --configure -a && \
printf '$_vos_locale_gen' > /etc/locale.gen && locale-gen && \
exit"; then
            _native_ok=1
        else
            log_warn "native unpack path failed — falling back to emulated apt install"
        fi
    fi
    if [ "${_native_ok:-0}" = 0 ]; then
        # nexus-dkms refuses to unpack without kernel headers, and one apt
        # transaction does not order the headers first: install them alone.
        _hdr_pkgs="$(printf '%s\n' $_base_pkgs $_dev_pkgs | { grep '^linux-headers-' || true; } | tr '\n' ' ')"
        chroot_isolated "$_chroot_dir" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "\
{ [ -z '$_hdr_pkgs' ] || apt install -y --no-install-recommends $_hdr_pkgs; } && \
apt install -y --no-install-recommends $_base_pkgs $_dev_pkgs \$DEBUG_PACKAGES && \
printf '$_vos_locale_gen' > /etc/locale.gen && locale-gen && \
exit"
    fi

    ls "$_chroot_dir/lib/modules" | head -n1 > "$_basedir/imagekernelversion.conf"

    qemu_eject "$_chroot_dir" "$_arch"
    chroot_umount "$_chroot_dir"

    log_info "Chroot created at $_chroot_dir"
}

chroot_regenerate() {
    _basedir="$1"
    _arch="$2"
    _chroot_dir="$_basedir/image_tree/chroot"

    if [ -d "$_chroot_dir" ]; then
        log_step "Regenerating chroot..."
        chroot_umount "$_chroot_dir"
        # A bind mount still attached would let rm reach the host.
        if findmnt -rn -o TARGET | grep -qF "$_chroot_dir/"; then
            die "Still mounted under $_chroot_dir; unmount it and retry."
        fi
        sudo rm -rf --one-file-system "$_chroot_dir"
    fi

    chroot_create "$_basedir" "$_arch"
}
