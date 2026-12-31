#!/bin/sh

# bake.sh sets LIB_DIR before it sources this file.
. "${LIB_DIR:-$(dirname "$0")/lib}/blob-manifest.sh"

# Chroot script for the opt-in NVIDIA lane: $1 is its package list (empty
# prints nothing), $2 the kernel version, literal or a chroot variable.
# Debian's dkms.conf refuses PREEMPT_RT and --force does not bypass it.
nvidia_dkms_stage() {
    [ -n "$1" ] || return 0
    cat <<EOF
for _conf in /usr/src/nvidia-current-*/dkms.conf; do
    if [ -f "\$_conf" ]; then sed -i 's|^BUILD_EXCLUSIVE_CONFIG=|#&|' "\$_conf"; fi
done
IGNORE_PREEMPT_RT_PRESENCE=1 dkms autoinstall -k "$2" || { dkms status; exit 1; }
dkms status | grep -i nvidia || exit 1
EOF
}

# Copy the .debs in $1 into $2, leaving out the build-only vos-buildtools and dh-vos.
image_copy_localdebs() {
    for _deb in "$1"/*.deb; do
        case "$(dpkg-deb -f "$_deb" Package)" in
            vos-buildtools|dh-vos) continue ;;
        esac
        sudo cp "$_deb" "$2"
    done
}

# Cleanup for the loop-device image builders. Reads _mnt, _loop, _raw; idempotent (success path + trap).
_loop_image_cleanup() {
    # Deepest first, so lazy umounts on parents aren't blocked by children.
    if [ -n "$_mnt" ]; then
        for _mp in $(awk -v m="$_mnt" '$2 ~ "^"m {print $2}' /proc/mounts | sort -r); do
            sudo umount "$_mp" 2>/dev/null \
                || sudo umount -l "$_mp" 2>/dev/null || true
        done
    fi

    sudo udevadm settle 2>/dev/null || true

    # Lazy umounts release the bdev asynchronously; immediate detach can hit EBUSY.
    if [ -n "$_loop" ]; then
        _i=0
        while [ $_i -lt 10 ]; do
            sudo losetup -d "$_loop" 2>/dev/null && break
            _i=$((_i + 1))
            sleep 0.2
        done
    fi

    # Detach anything still on $_raw (udisks auto-mounts, partition children).
    if [ -n "$_raw" ] && [ -f "$_raw" ]; then
        for _stale in $(sudo losetup -j "$_raw" -O NAME --noheadings 2>/dev/null); do
            for _mp in $(awk -v dev="$_stale" '$1 ~ dev {print $2}' /proc/mounts \
                    | sort -r); do
                sudo umount "$_mp" 2>/dev/null \
                    || sudo umount -l "$_mp" 2>/dev/null || true
            done
            sudo losetup -d "$_stale" 2>/dev/null || true
        done
    fi
}

_iso_cleanup() {
    sudo umount -l "$_chroot_dir/var/cache/apt/archives" 2>/dev/null || true
    sudo umount -l "$_chroot_dir/proc/" 2>/dev/null || true
    sudo umount -l "$_chroot_dir/tmp/"  2>/dev/null || true
}

# Set a GPT partition's type GUID (parted can't). GUIDs are mixed-endian;
# both headers' CRCs are rewritten so the table stays valid.
_gpt_set_type_guid() {
    _gpt_disk="$1"
    _gpt_num="$2"
    _gpt_guid="$3"
    require_cmd python3 "python3"
    sudo python3 - "$_gpt_disk" "$_gpt_num" "$_gpt_guid" <<'PYEOF'
import struct, sys, uuid, zlib
disk, num, guid = sys.argv[1], int(sys.argv[2]), sys.argv[3]
SECTOR = 512
with open(disk, "rb") as f:
    f.seek(SECTOR)  # primary header
    hdr = bytearray(f.read(SECTOR))
    if hdr[:8] != b"EFI PART":
        sys.exit("no GPT header at LBA 1")
    entries_lba = struct.unpack_from("<Q", hdr, 72)[0]
    count = struct.unpack_from("<I", hdr, 80)[0]
    entry_size = struct.unpack_from("<I", hdr, 84)[0]
    if num < 1 or num > count:
        sys.exit("partition number out of range")
    f.seek(entries_lba * SECTOR)
    entries = bytearray(f.read(count * entry_size))
off = (num - 1) * entry_size
entries[off:off + 16] = uuid.UUID(guid).bytes_le
crc = zlib.crc32(bytes(entries)) & 0xffffffff
with open(disk, "r+b") as f:
    f.seek(entries_lba * SECTOR)
    f.write(entries)
    # primary header at LBA 1; backup header is last LBA
    f.seek(0, 2)
    last_lba = f.tell() // SECTOR - 1
    for hdr_lba in (1, last_lba):
        f.seek(hdr_lba * SECTOR)
        h = bytearray(f.read(SECTOR))
        if h[:8] != b"EFI PART":
            continue
        struct.pack_into("<I", h, 88, crc)
        h[16:20] = b"\x00\x00\x00\x00"
        hcrc = zlib.crc32(bytes(h[:92])) & 0xffffffff
        struct.pack_into("<I", h, 16, hcrc)
        f.seek(hdr_lba * SECTOR)
        f.write(h)
print(f"set part {num} type {guid} (entries CRC {crc:#x})")
PYEOF
}

# EFI raw image built without loop devices or mounts (works in containers): mke2fs -d for root,
# mtools for the ESP, sfdisk + dd for the table. UUIDs are generated first so fstab/grub.cfg exist before any fs.
create_raw() {
    _basedir="$1"
    _arch="$2"
    _efi_target="$(arch_to_efi_target "$_arch")"
    [ -n "$_efi_target" ] || die "EFI raw images not supported on $_arch."

    _chroot_dir="$_basedir/image_tree/chroot"
    [ -d "$_chroot_dir" ] || die "No chroot at $_chroot_dir. Run setupenv first."

    _imagekernelversion=$(cat "$_basedir/imagekernelversion.conf" 2>/dev/null \
        || die "imagekernelversion.conf not found. Run setupenv first.")

    _count=$(ls -1 "$_basedir"/*.deb 2>/dev/null | wc -l)
    if [ "$_count" -eq 0 ]; then
        die "No deb files generated! Run cpack inside $_basedir/"
    fi

    require_cmd rsync rsync
    require_cmd sfdisk fdisk
    require_cmd mke2fs e2fsprogs
    require_cmd mkfs.vfat dosfstools
    require_cmd mcopy mtools
    require_cmd mmd mtools

    _raw="$_basedir/output/vos-uefi.raw"
    _hostname="vitruvian"
    _user=""
    _pass=""
    _ovmf_vars="$_basedir/OVMF_VARS.fd"
    _host_shared="$_basedir/shared"
    _guest_mnt="/mnt/host_shared"
    # The 9p share only exists under bake's QEMU; opt-in so other boots
    # don't try to mount it.
    _shared_fstab=""
    if [ "${VOS_HOST_SHARED:-0}" = 1 ]; then
        _shared_fstab="host_shared      $_guest_mnt  9p     trans=virtio,version=9p2000.L,rw,nofail 0 0"
    fi

    # 4.5 GiB disk unless --size, nothing grows it on boot: 128 MiB ESP
    # (GRUB loaders), the rest root.
    _disk_mib="${VOS_RAW_DISK_MIB:-4608}"
    [ "$_disk_mib" -ge 1024 ] || die "raw disk must be at least 1G"
    _esp_start_mib=1
    _esp_size_mib=128
    _root_start_mib=129
    _root_size_mib=$((_disk_mib - _root_start_mib - 1))  # -1MiB for GPT backup

    _root_dir="$_basedir/image_tree/raw_root"
    _esp_dir="$_basedir/image_tree/raw_esp"
    _root_img="$_basedir/image_tree/scratch/root.img"
    _esp_img="$_basedir/image_tree/scratch/esp.img"

    sudo rm -rf "$_root_dir" "$_esp_dir"
    mkdir -p "$_basedir/output" "$_host_shared" "$_basedir/image_tree/scratch"
    sudo mkdir -p "$_root_dir" "$_esp_dir"

    # fstab/grub.cfg need the ids before any mkfs.
    _root_uuid="$(cat /proc/sys/kernel/random/uuid)"
    _esp_volid="$(od -An -tx4 -N4 /dev/urandom | tr -d ' \n' | tr 'a-f' 'A-F')"
    _esp_uuid="${_esp_volid%????}-${_esp_volid#????}"

    log_step "Assembling root filesystem tree (no loop device)..."
    sudo rsync -aHAXx --numeric-ids \
        --exclude='/proc/*' --exclude='/sys/*' --exclude='/dev/*' \
        --exclude='/tmp/*'  --exclude='/run/*'  --exclude='/localdeb' \
        --exclude='/scratch' \
        "$_chroot_dir/" "$_root_dir/"

    sudo mkdir -p "$_root_dir/proc" "$_root_dir/sys" "$_root_dir/dev" \
        "$_root_dir/run" "$_root_dir/tmp" "$_root_dir/boot/efi"
    sudo mount -t proc proc "$_root_dir/proc"
    sudo mount --rbind /sys "$_root_dir/sys"; sudo mount --make-rslave "$_root_dir/sys"
    sudo mount --rbind /dev "$_root_dir/dev"; sudo mount --make-rslave "$_root_dir/dev"
    sudo cp -L /etc/resolv.conf "$_root_dir/etc/resolv.conf"

    _assembly_cleanup() {
        for _mp in "$_root_dir/var/cache/apt/archives" "$_root_dir/proc" \
                   "$_root_dir/sys" "$_root_dir/dev"; do
            sudo umount -l "$_mp" 2>/dev/null || true
        done
    }
    trap '_assembly_cleanup' EXIT INT TERM

    qemu_inject "$_root_dir" "$_arch"
    chroot_mount_deb_cache "$_root_dir" "$(chroot_cache_dir "$_basedir")"

    sudo mkdir -p "$_root_dir/localdeb"
    image_copy_localdebs "$_basedir" "$_root_dir/localdeb/"
    vos_localdeb_source "$_root_dir" /localdeb

    log_step "Configuring system, installing Vitruvian, and setting up bootloader..."

    _raw_pkgs="$(get_raw_image_packages "$_arch")"
    _nvidia_pkgs="$(get_nvidia_image_packages "$_arch")"
    [ -z "$_nvidia_pkgs" ] || _raw_pkgs="$_raw_pkgs $_nvidia_pkgs"
    _raw_dev_pkgs="$(get_dev_packages "$_arch")"
    _raw_kver="$(ls -1 "$_root_dir/lib/modules" | sort -V | tail -1)"
    sudo chroot "$_root_dir" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "set -e
# The lists date from the rootfs bootstrap: the repo may have published since
# and dropped the versions they name.
apt-get update
apt-get install -y --download-only --no-install-recommends $_raw_pkgs \
    dkms build-essential linux-headers-$_raw_kver /localdeb/*.deb
# The offline step below removes vos with nexus-dkms and autoremoves, then reinstalls
# /localdeb: fetch the whole dependency closure of the local debs, installed or not.
: > /tmp/vos-empty-status
apt-get install -y --download-only --no-install-recommends \
    -o Dir::State::status=/tmp/vos-empty-status /localdeb/*.deb
rm -f /tmp/vos-empty-status" \
        || die "raw package download failed"
    chroot_isolated "$_root_dir" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "set -e

umount /sys/firmware/efi/efivars 2>/dev/null || true

# Not vos: libxcb1 depends on it, removing it cascades through X, GL and PipeWire.
apt-get remove -y nexus-dkms 2>/dev/null || true

# Before anything builds an initramfs: /proc/swaps would hand it the build host's swap.
mkdir -p /etc/initramfs-tools/conf.d
echo RESUME=none > /etc/initramfs-tools/conf.d/resume

rm -f /usr/share/initramfs-tools/hooks/live*
rm -f /usr/share/initramfs-tools/scripts/live*
rm -f /etc/initramfs-tools/conf.d/live*
dpkg --purge --force-all live-boot live-boot-initramfs-tools \
    live-config live-config-systemd live-tools 2>/dev/null || true
apt-get -y autoremove --purge 2>/dev/null || true

apt-get install -y --no-install-recommends $_raw_pkgs

_kver=\$(ls -1 /lib/modules | sort -V | tail -1)
apt-get install -y --no-install-recommends dkms build-essential \"linux-headers-\$_kver\"

apt-get install -y --no-install-recommends --reinstall --allow-downgrades /localdeb/*.deb
for _d in /localdeb/*.deb; do _n=\$(dpkg-deb -f \$_d Package); [ \"\$(dpkg-query -W -f='\${Version}' \$_n 2>/dev/null)\" = \"\$(dpkg-deb -f \$_d Version)\" ] || { echo \"local deb \$_n is not installed at its own version\" >&2; exit 1; }; done

$(nvidia_dkms_stage "$_nvidia_pkgs" '$_kver')

# The root is a copy of the build chroot; drop its -dev packages, autoremove keeps what dkms needs.
for _p in $_raw_dev_pkgs libpwquality-dev; do apt-mark auto \"\$_p\" >/dev/null 2>&1 || true; done
apt-mark manual $(get_kernel_headers_package "$_arch") >/dev/null 2>&1 || true
apt-get autoremove -y --purge

depmod -v \"\$_kver\"

ln -sfn boot/vmlinuz-\$_kver /vmlinuz
ln -sfn boot/initrd.img-\$_kver /initrd.img

mkdir -p /etc/default
# update-grub's generated entries need rw root, or the installed system hangs at boot.
# Safe Mode/Debug come from the vos package's /etc/grub.d/15_vos.
if [ ! -f /usr/share/vos/grub/grub ]; then
    echo missing packaged /usr/share/vos/grub/grub >&2
    exit 1
fi
cp /usr/share/vos/grub/grub /etc/default/grub

mkdir -p /boot/grub
update-grub
# Probed from the build host's root; unused at boot.
rm -f /boot/grub/grub.cfg

cat > /etc/fstab <<FSTABEOF
UUID=$_root_uuid /            ext4   defaults,relatime,errors=remount-ro  0 1
UUID=$_esp_uuid  /boot/efi    vfat   umask=0077,shortname=mixed  0 2
$_shared_fstab
FSTABEOF

[ -z \"$_shared_fstab\" ] || mkdir -p $_guest_mnt
rm -rf /localdeb" || die "raw chroot bash-c failed"

    if [ "${VOS_HOST_SHARED:-0}" = 1 ]; then
        # 9p over virtio has no suspend support: its queues die after S3 and the share hangs.
        # Unmount before sleep, rebind the device for fresh queues and remount after.
        sudo mkdir -p "$_root_dir/usr/lib/systemd/system-sleep"
        sudo tee "$_root_dir/usr/lib/systemd/system-sleep/vos-host-shared" \
            >/dev/null <<SLEEPEOF
#!/bin/sh
D=/sys/bus/virtio/drivers/9pnet_virtio
case "\$1" in
pre)
    umount $_guest_mnt 2>/dev/null || umount -l $_guest_mnt 2>/dev/null
    ;;
post)
    for d in "\$D"/virtio*; do
        [ -e "\$d" ] || continue
        n=\$(basename "\$d")
        echo "\$n" > "\$D/unbind" && echo "\$n" > "\$D/bind"
    done
    mount $_guest_mnt 2>/dev/null
    ;;
esac
exit 0
SLEEPEOF
        sudo chmod 0755 "$_root_dir/usr/lib/systemd/system-sleep/vos-host-shared"
    fi

    _common_chroot_setup "$_root_dir" "$_hostname" "$_user" "$_pass" 0 \
        || die "_common_chroot_setup failed"

    case "$_arch" in
        amd64)   _boot_efi="BOOTX64.EFI" ;;
        arm64)   _boot_efi="BOOTAA64.EFI" ;;
        riscv64) _boot_efi="BOOTRISCV64.EFI" ;;
    esac

    log_step "Building standalone EFI bootloader ($_efi_target)..."

    BUILD_TYPE="Debug"
    _sshdebug=0
    if [ -f "$_basedir/buildconfig.conf" ]; then
        . "$_basedir/buildconfig.conf"
        BUILD_TYPE="${CMAKE_BUILD_TYPE:-Debug}"
        [ "${VOS_SSHDEBUG:-0}" = 1 ] && _sshdebug=1
    fi
    # The Debug GRUB entry boots with sshdebug; stage the SSH side to match.
    _debug_ssh_setup "$_root_dir" || die "_debug_ssh_setup failed"
    _debug_menuentry="menuentry \"Vitruvian (SSH Debug)\" {
    linux (\$root)/vmlinuz root=UUID=$_root_uuid rw console=tty0 console=ttyS0,115200 earlyprintk=ttyS0,115200 ignore_loglevel systemd.show_status=true vitruvian.sshdebug
    initrd (\$root)/initrd.img
}"

    cat > "$_basedir/image_tree/scratch/raw_embedded_grub.cfg" <<EOF
insmod part_gpt
insmod fat
insmod ext2
insmod search
insmod search_fs_uuid
insmod linux
insmod normal
insmod all_video
insmod gfxterm
search --no-floppy --fs-uuid --set=root $_root_uuid
set timeout=3
# One-shot next_entry from the ESP grubenv (vm-boot-recovery.sh sets it).
search --no-floppy --fs-uuid --set=esp $_esp_uuid
if [ -n "\$esp" -a -s "(\$esp)/boot/grub/grubenv" ]; then
    load_env -f "(\$esp)/boot/grub/grubenv"
    if [ -n "\$next_entry" ]; then
        set default="\$next_entry"
        set next_entry=
        save_env -f "(\$esp)/boot/grub/grubenv" next_entry
    fi
fi
menuentry "Vitruvian" {
    linux (\$root)/vmlinuz root=UUID=$_root_uuid rw quiet splash loglevel=3 systemd.show_status=false rd.udev.log_priority=3 fsck.mode=auto fsck.repair=preen console=ttyS0,115200 earlyprintk=ttyS0,115200
    initrd (\$root)/initrd.img
}
menuentry "Vitruvian (Safe Mode)" {
    insmod all_video
    set gfxpayload=1024x768x32,1024x768,800x600,auto
    linux (\$root)/vmlinuz root=UUID=$_root_uuid rw nomodeset acpi=off noapic nosmp console=tty0 console=ttyS0,115200 earlyprintk=ttyS0,115200 ignore_loglevel systemd.show_status=true vitruvian.safemode vitruvian.disable_user_addons
    initrd (\$root)/initrd.img
}
menuentry "Vitruvian (Recovery)" {
    linux (\$root)/vmlinuz root=UUID=$_root_uuid rw console=tty0 console=ttyS0,115200 earlyprintk=ttyS0,115200 ignore_loglevel vitruvian.recovery systemd.unit=rescue.target
    initrd (\$root)/initrd.img
}
$_debug_menuentry
if [ "\$grub_platform" = "efi" ]; then
    menuentry "UEFI Firmware Settings" {
        fwsetup
    }
fi
EOF

    if [ "$_arch" = amd64 ]; then
        require_cmd grub-mkstandalone grub-common
        grub-mkstandalone \
            --format="$_efi_target" \
            --output="$_basedir/image_tree/scratch/$_boot_efi" \
            --locales="" --fonts="" \
            "boot/grub/grub.cfg=$_basedir/image_tree/scratch/raw_embedded_grub.cfg"
        log_step "Building 32-bit EFI stub (BOOTIA32.EFI) for 32-bit UEFI firmware..."
        sudo cp "$_basedir/image_tree/scratch/raw_embedded_grub.cfg" \
            "$_root_dir/tmp/grub_ia32.cfg"
        chroot_isolated "$_root_dir" grub-mkstandalone \
            --directory=/usr/lib/grub/i386-efi \
            --format=i386-efi \
            --output=/tmp/BOOTIA32.EFI \
            --locales="" --fonts="" \
            "boot/grub/grub.cfg=/tmp/grub_ia32.cfg"
        sudo cp "$_root_dir/tmp/BOOTIA32.EFI" \
            "$_basedir/image_tree/scratch/BOOTIA32.EFI"
        sudo rm -f "$_root_dir/tmp/BOOTIA32.EFI" "$_root_dir/tmp/grub_ia32.cfg"
    else
        # The host rarely carries foreign-arch grub modules; the configured
        # root has them (grub-efi-arm64-bin etc. via get_raw_image_packages).
        sudo mkdir -p "$_root_dir/scratch"
        sudo cp "$_basedir/image_tree/scratch/raw_embedded_grub.cfg" \
            "$_root_dir/scratch/grub.cfg"
        chroot_isolated "$_root_dir" /usr/bin/grub-mkstandalone \
            --directory="/usr/lib/grub/$_efi_target" \
            --format="$_efi_target" \
            --output="/scratch/$_boot_efi" \
            --locales="" --fonts="" \
            "boot/grub/grub.cfg=/scratch/grub.cfg"
        sudo cp "$_root_dir/scratch/$_boot_efi" \
            "$_basedir/image_tree/scratch/$_boot_efi"
        sudo rm -rf "$_root_dir/scratch"
    fi

    # EFI binaries go to the ESP staging dir, not the root tree.
    sudo mkdir -p "$_esp_dir/EFI/BOOT"
    sudo cp "$_basedir/image_tree/scratch/$_boot_efi" "$_esp_dir/EFI/BOOT/$_boot_efi"
    if [ "$_arch" = amd64 ]; then
        sudo cp "$_basedir/image_tree/scratch/BOOTIA32.EFI" "$_esp_dir/EFI/BOOT/BOOTIA32.EFI"
    fi

    # Staged next to the EFI binaries; ESP assembly mcopy's it into the image.
    sudo mkdir -p "$_esp_dir/boot/grub"
    # GRUB only accepts a block of exactly 1024 bytes, padded with '#'.
    { printf '# GRUB Environment Block\n'; head -c 999 /dev/zero | tr '\0' '#'; } \
        | sudo tee "$_esp_dir/boot/grub/grubenv" >/dev/null

    _mark_installed_root "$_root_dir" ext4
    _seal_machine_identity "$_root_dir"
    qemu_eject "$_root_dir" "$_arch"

    _assembly_cleanup
    trap - EXIT INT TERM

    mountpoint -q "$_root_dir/var/cache/apt/archives" \
        || sudo rm -f "$_root_dir"/var/cache/apt/archives/*.deb
    sudo rm -f "$_root_dir"/var/cache/apt/*.bin
    sudo rm -f "$_root_dir/var/lib/apt/lists/lock"
    sudo rm -rf "$_root_dir/var/lib/apt/lists/partial"

    log_step "Building populated filesystem images (no mount)..."
    rm -f "$_esp_img" "$_root_img"

    # ESP: empty FAT32 image, files injected with mtools (no mount needed).
    truncate -s "${_esp_size_mib}M" "$_esp_img"
    mkfs.vfat -F32 -i "$_esp_volid" "$_esp_img" >/dev/null
    mmd -i "$_esp_img" ::/EFI ::/EFI/BOOT ::/boot ::/boot/grub
    mcopy -i "$_esp_img" "$_esp_dir/EFI/BOOT/$_boot_efi" "::/EFI/BOOT/$_boot_efi"
    if [ "$_arch" = amd64 ]; then
        mcopy -i "$_esp_img" "$_esp_dir/EFI/BOOT/BOOTIA32.EFI" ::/EFI/BOOT/BOOTIA32.EFI
    fi
    mcopy -i "$_esp_img" "$_esp_dir/boot/grub/grubenv" ::/boot/grub/grubenv

    # mke2fs -d populates root from a directory, keeping owner/perms/xattrs.
    sudo mke2fs -F -t ext4 -I 512 \
        -O ^ea_inode,^orphan_file,^metadata_csum_seed,^casefold,^encrypt,^verity \
        -L vitruvian-root -U "$_root_uuid" \
        -d "$_root_dir" "$_root_img" "${_root_size_mib}M" >/dev/null
    sudo chown "$(id -u)":"$(id -g)" "$_root_img"

    log_step "Writing partition table and assembling the disk image..."
    rm -f "$_raw"
    truncate -s "${_disk_mib}M" "$_raw"
    sfdisk --quiet "$_raw" <<SFDISKEOF
label: gpt
unit: sectors

start=$((_esp_start_mib * 2048)), size=$((_esp_size_mib * 2048)), type=U, name="ESP"
start=$((_root_start_mib * 2048)), size=$((_root_size_mib * 2048)), type=L, name="primary"
SFDISKEOF

    dd if="$_esp_img"  of="$_raw" bs=1M seek="$_esp_start_mib"  conv=notrunc status=none
    dd if="$_root_img" of="$_raw" bs=1M seek="$_root_start_mib" conv=notrunc status=none

    rm -f "$_esp_img" "$_root_img"
    sudo rm -rf "$_root_dir" "$_esp_dir"

    log_step "Copying OVMF vars..."
    if [ -f /usr/share/OVMF/OVMF_VARS_4M.fd ]; then
        cp -f /usr/share/OVMF/OVMF_VARS_4M.fd "$_ovmf_vars"
        log_info "Copied OVMF_VARS.fd locally"
    else
        log_warn "OVMF_VARS_4M.fd not found. Install package 'ovmf'."
    fi

    blob_manifest_emit "$_basedir/output" "$_raw" "raw" "$_arch" \
        "bake build --image-type=raw"

    log_info "RAW image created: $_raw"
}


create_iso() {
    _basedir="$1"
    _arch="$2"
    mkdir -p "$_basedir/output"
    _efi_target="$(arch_to_efi_target "$_arch")"
    _imagekernelversion=$(cat "$_basedir/imagekernelversion.conf" 2>/dev/null || die "imagekernelversion.conf not found. Run setupenv first.")

    BUILD_TYPE="Debug"
    _sshdebug=0
    if [ -f "$_basedir/buildconfig.conf" ]; then
        . "$_basedir/buildconfig.conf"
        BUILD_TYPE="${CMAKE_BUILD_TYPE:-Debug}"
        [ "${VOS_SSHDEBUG:-0}" = 1 ] && _sshdebug=1
    fi

    _count=$(ls -1 "$_basedir"/*.deb 2>/dev/null | wc -l)
    if [ "$_count" -eq 0 ]; then
        die "No deb files generated! Run cpack inside $_basedir/"
    fi

    _chroot_dir="$_basedir/image_tree/chroot"
    trap '_iso_cleanup' EXIT INT TERM
    sudo mkdir -p "$_chroot_dir/tmp" "$_chroot_dir/proc"
    sudo mount -o bind "$_basedir/" "$_chroot_dir/tmp/"
    sudo mount -t proc proc "$_chroot_dir/proc/"

    qemu_inject "$_chroot_dir" "$_arch"

    chroot_mount_deb_cache "$_chroot_dir" "$(chroot_cache_dir "$_basedir")"

    if [ -f "$_basedir/image_tree/image/live/filesystem.squashfs" ]; then
        log_info "Removing previous squashfs image..."
        rm -f "$_basedir/image_tree/image/live/filesystem.squashfs"
    fi

    _iso_pkgs="$(get_iso_image_packages "$_arch")"
    _nvidia_pkgs="$(get_nvidia_image_packages "$_arch")"
    [ -z "$_nvidia_pkgs" ] || _iso_pkgs="$_iso_pkgs $_nvidia_pkgs"
    _iso_debs=""
    for _deb in "$_basedir"/*.deb; do
        case "$(dpkg-deb -f "$_deb" Package)" in
            vos-buildtools|dh-vos) continue ;;
        esac
        _iso_debs="$_iso_debs /tmp/${_deb##*/}"
    done
    vos_localdeb_source "$_chroot_dir" /tmp
    _iso_dev_pkgs="$(get_dev_packages "$_arch")"
    log_step "Installing debs into chroot..."
    sudo chroot "$_chroot_dir" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "set -e
apt-get install -y --download-only --no-install-recommends --allow-downgrades dkms build-essential linux-headers-$_imagekernelversion $_iso_pkgs $_iso_debs" \
        || die "iso package download failed"
    chroot_isolated "$_chroot_dir" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "set -e
# Not vos: libxcb1 depends on it, removing it cascades through X, GL and PipeWire.
apt-get remove -y nexus-dkms || true
# Before anything builds an initramfs: /proc/swaps would hand it the build host's swap.
mkdir -p /etc/initramfs-tools/conf.d
echo RESUME=none > /etc/initramfs-tools/conf.d/resume
apt-get install -y --no-install-recommends dkms build-essential linux-headers-$_imagekernelversion $_iso_pkgs
apt-get install -y --no-install-recommends --reinstall --allow-downgrades $_iso_debs
$(nvidia_dkms_stage "$_nvidia_pkgs" "$_imagekernelversion")
# Purge the build-only -dev packages, and what earlier vos versions pulled in
# (e.g. fonts-noto-extra); dkms keeps what it needs. bake build reinstalls them.
for _p in $_iso_dev_pkgs libpwquality-dev; do apt-mark auto \"\$_p\" >/dev/null 2>&1 || true; done
apt-mark manual $(get_kernel_headers_package "$_arch") >/dev/null 2>&1 || true
apt-get autoremove -y --purge
depmod -v $_imagekernelversion" || die "iso chroot bash-c failed (dpkg/kernel stage)"
    # /tmp is the bind-mounted build dir: keep the index out of it.
    rm -f "$_basedir/Packages" "$_basedir/Release"

    _common_chroot_setup "$_chroot_dir" "vitruvian" "" "" 1 \
        || die "_common_chroot_setup failed"

    _debug_ssh_setup "$_chroot_dir" || die "_debug_ssh_setup failed"

    _seal_machine_identity "$_chroot_dir"
    qemu_eject "$_chroot_dir" "$_arch"

    _iso_cleanup
    trap - EXIT INT TERM

    log_step "Creating ISO structure..."
    sudo mkdir -p "$_basedir/image_tree/scratch"
    sudo mkdir -p "$_basedir/image_tree/image/live"
    sudo chown "$(id -u):$(id -g)" "$_basedir/image_tree/scratch" "$_basedir/image_tree/image" "$_basedir/image_tree/image/live"

    # Empty mountpoints excluded from the squashfs.
    for _d in dev/hugepages dev/mqueue run/lock \
              sys/kernel/debug sys/kernel/tracing \
              sys/fs/fuse/connections sys/kernel/config; do
        sudo mkdir -p "$_chroot_dir/$_d"
    done

    log_step "Compressing chroot..."
    # zstd: faster reads for a live ISO than xz's ~19% smaller media (kernel supports both).
    case "${VOS_SQUASHFS_COMP:-zstd}" in
        zstd) _sq_comp_args="-comp zstd -Xcompression-level ${VOS_SQUASHFS_LEVEL:-15}" ;;
        xz)   _sq_comp_args="-comp xz -Xdict-size 100%" ;;
        *)    die "VOS_SQUASHFS_COMP must be xz or zstd (got '${VOS_SQUASHFS_COMP}')" ;;
    esac
    log_info "squashfs compressor: ${VOS_SQUASHFS_COMP:-zstd}"
    sudo mksquashfs \
        "$_chroot_dir" \
        "$_basedir/image_tree/image/live/filesystem.squashfs" \
        -b 1048576 $_sq_comp_args -xattrs \
        -wildcards -e 'var/lib/apt/lists/lock' \
        'var/lib/apt/lists/partial' 'var/cache/apt/*.bin' \
        'var/cache/apt/archives/*.deb'

    log_step "Copying kernel and initramfs..."
    # riscv64's linux-image ships an uncompressed vmlinux-<ver> (no vmlinuz-);
    # the /vmlinuz symlink in the chroot root points at whichever exists.
    if [ ! -f "$_chroot_dir/boot/vmlinuz-$_imagekernelversion" ] \
       && [ -f "$_chroot_dir/boot/vmlinux-$_imagekernelversion" ]; then
        log_step "riscv64: using uncompressed vmlinux-$_imagekernelversion"
        cp "$_chroot_dir/boot/vmlinux-$_imagekernelversion" "$_basedir/image_tree/image/vmlinuz"
    else
        cp "$_chroot_dir/boot/vmlinuz-$_imagekernelversion" "$_basedir/image_tree/image/vmlinuz"
    fi
    cp "$_chroot_dir/boot/initrd.img-$_imagekernelversion" "$_basedir/image_tree/image/initrd"

    log_step "Creating GRUB menu..."
    cat <<'EOF' >"$_basedir/image_tree/scratch/grub.cfg"
insmod all_video
search --set=root --file /VITRUVIAN_CUSTOM
set default="0"
set timeout=3
set hidden_timeout=0
menuentry "Vitruvian Live" {
    linux /vmlinuz boot=live overlay.xino_auto=Y noeject quiet splash loglevel=3 systemd.show_status=false rd.udev.log_priority=3 console=tty0 console=ttyS0,115200 earlyprintk=ttyS0,115200 oops=panic panic_on_warn=1 panic=0
    initrd /initrd
}
menuentry "Vitruvian Live (Safe Mode)" {
    insmod all_video
    set gfxpayload=1024x768x32,1024x768,800x600,auto
    linux /vmlinuz boot=live overlay.xino_auto=Y noeject nomodeset acpi=off noapic nosmp console=tty0 console=ttyS0,115200 earlyprintk=ttyS0,115200 ignore_loglevel systemd.show_status=true vitruvian.safemode vitruvian.disable_user_addons
    initrd /initrd
}
menuentry "Vitruvian Live (Recovery)" {
    linux /vmlinuz boot=live overlay.xino_auto=Y noeject console=tty0 console=ttyS0,115200 earlyprintk=ttyS0,115200 ignore_loglevel vitruvian.recovery systemd.unit=rescue.target
    initrd /initrd
}
EOF

    cat <<EOF >>"$_basedir/image_tree/scratch/grub.cfg"
menuentry "Vitruvian Live (SSH Debug)" {
    linux /vmlinuz boot=live overlay.xino_auto=Y noeject console=tty0 console=ttyS0,115200 earlyprintk=ttyS0,115200 ignore_loglevel systemd.show_status=true vitruvian.sshdebug
    initrd /initrd
}
EOF

    cat <<'EOF' >>"$_basedir/image_tree/scratch/grub.cfg"
if [ "$grub_platform" = "efi" ]; then
    menuentry "UEFI Firmware Settings" {
        fwsetup
    }
fi
EOF

    touch "$_basedir/image_tree/image/VITRUVIAN_CUSTOM"

    case "$_arch" in
        amd64)   _efi_name="bootx64.efi" ;;
        arm64)   _efi_name="bootaa64.efi" ;;
        riscv64) _efi_name="bootriscv64.efi" ;;
    esac

    log_step "Building EFI bootloader ($_efi_target)..."
    if [ "$_arch" = "amd64" ]; then
        grub-mkstandalone \
            --format="$_efi_target" \
            --output="$_basedir/image_tree/scratch/$_efi_name" \
            --locales="" \
            --fonts="" \
            "boot/grub/grub.cfg=$_basedir/image_tree/scratch/grub.cfg"
        log_step "Building 32-bit EFI bootloader (i386-efi) for 32-bit UEFI firmware..."
        sudo cp "$_basedir/image_tree/scratch/grub.cfg" \
            "$_chroot_dir/tmp/grub_ia32.cfg"
        chroot_isolated "$_chroot_dir" grub-mkstandalone \
            --directory=/usr/lib/grub/i386-efi \
            --format=i386-efi \
            --output=/tmp/bootia32.efi \
            --locales="" \
            --fonts="" \
            "boot/grub/grub.cfg=/tmp/grub_ia32.cfg"
        sudo cp "$_chroot_dir/tmp/bootia32.efi" \
            "$_basedir/image_tree/scratch/bootia32.efi"
        sudo rm -f "$_chroot_dir/tmp/bootia32.efi" "$_chroot_dir/tmp/grub_ia32.cfg"
    else
        sudo mkdir -p "$_basedir/image_tree/chroot/scratch"
        sudo cp "$_basedir/image_tree/scratch/grub.cfg" "$_basedir/image_tree/chroot/scratch/"
        chroot_isolated "$_basedir/image_tree/chroot" /usr/bin/grub-mkstandalone \
            --directory="/usr/lib/grub/$_efi_target" \
            --format="$_efi_target" \
            --output="/scratch/$_efi_name" \
            --locales="" \
            --fonts="" \
            "boot/grub/grub.cfg=/scratch/grub.cfg"
        sudo cp "$_basedir/image_tree/chroot/scratch/$_efi_name" "$_basedir/image_tree/scratch/"
    fi

    log_step "Creating EFI boot image..."
    _saved_pwd="$PWD"
    cd "$_basedir/image_tree/scratch"
    dd if=/dev/zero of=efiboot.img bs=1M count=10
    sudo mkfs.vfat efiboot.img
    mmd -i efiboot.img efi efi/boot
    mcopy -i efiboot.img "./$_efi_name" ::efi/boot/
    if [ "$_arch" = "amd64" ] && [ -f "./bootia32.efi" ]; then
        mcopy -i efiboot.img "./bootia32.efi" ::efi/boot/
    fi

    if [ "$_arch" = "amd64" ]; then
        log_step "Building legacy BIOS bootloader..."
        grub-mkstandalone \
            --format=i386-pc \
            --output="$_basedir/image_tree/scratch/core.img" \
            --install-modules="linux normal iso9660 biosdisk memdisk search tar ls all_video" \
            --modules="linux normal iso9660 biosdisk search all_video" \
            --locales="" \
            --fonts="" \
            "boot/grub/grub.cfg=$_basedir/image_tree/scratch/grub.cfg"

        cat \
            /usr/lib/grub/i386-pc/cdboot.img \
            "$_basedir/image_tree/scratch/core.img" \
            > "$_basedir/image_tree/scratch/bios.img"
    fi

    cd "$_saved_pwd"

    log_step "Generating ISO..."
    # One real GPT ESP, referenced by El Torito via --interval:appended_partition_2; not duplicated in the ISO tree.
    if [ "$_arch" = "amd64" ]; then
        xorriso \
            -as mkisofs \
            -iso-level 3 \
            -full-iso9660-filenames \
            -volid "VITRUVIAN_CUSTOM" \
            -eltorito-boot \
                boot/grub/bios.img \
                -no-emul-boot \
                -boot-load-size 4 \
                -boot-info-table \
                --eltorito-catalog boot/grub/boot.cat \
            --grub2-boot-info \
            --grub2-mbr /usr/lib/grub/i386-pc/boot_hybrid.img \
            -append_partition 2 0xef "$_basedir/image_tree/scratch/efiboot.img" \
            -appended_part_as_gpt \
            -eltorito-alt-boot \
            -e '--interval:appended_partition_2:all::' \
            -no-emul-boot \
            -isohybrid-gpt-basdat \
            -output "$_basedir/output/vos-uefi.iso" \
            -graft-points \
                "$_basedir/image_tree/image" \
                /boot/grub/bios.img="$_basedir/image_tree/scratch/bios.img"
    else
        xorriso \
            -as mkisofs \
            -iso-level 3 \
            -full-iso9660-filenames \
            -volid "VITRUVIAN_CUSTOM" \
            -append_partition 2 0xef "$_basedir/image_tree/scratch/efiboot.img" \
            -appended_part_as_gpt \
            -eltorito-alt-boot \
            -e '--interval:appended_partition_2:all::' \
            -no-emul-boot \
            -isohybrid-gpt-basdat \
            -output "$_basedir/output/vos-uefi.iso" \
            -graft-points \
                "$_basedir/image_tree/image"
    fi

    blob_manifest_emit "$_basedir/output" "$_basedir/output/vos-uefi.iso" \
        "iso" "$_arch" "bake build --image-type=iso"

    log_info "ISO created: $_basedir/output/vos-uefi.iso"
    log_info "Build type: $BUILD_TYPE"
    if [ "$_sshdebug" = 1 ]; then
        log_info "Debug entry staged - SSH: root or vos-live@<guest-ip> (password: live)"
    fi
}

_common_chroot_setup() {
    _mnt="$1"
    _hostname="$2"
    # $5: 1 = live ISO (boots via boot=live), 0 = installed-like image.
    _live="${5:-0}"
    chroot_isolated "$_mnt" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "set -e
echo '$_hostname' > /etc/hostname

# Rewrite /etc/hosts so it has the correct hostname.
cat > /etc/hosts <<HOSTSEOF
127.0.0.1	localhost
127.0.1.1	$_hostname

# The following lines are desirable for IPv6 capable hosts
::1     localhost ip6-localhost ip6-loopback
ff02::1 ip6-allnodes
ff02::2 ip6-allrouters
HOSTSEOF
chmod 0644 /etc/hosts

# /proc/swaps is not namespaced, so the initramfs resume hook would record the build host's swap
# and stall every boot 30 s. The setting is dropped again so installed systems use their own swap.
mkdir -p /etc/initramfs-tools/conf.d
echo RESUME=none > /etc/initramfs-tools/conf.d/resume
# Embed microcode for both CPU vendors, not only the build host's.
if [ -f /etc/default/intel-microcode ]; then
    sed -i 's/^#\?IUCODE_TOOL_INITRAMFS=.*/IUCODE_TOOL_INITRAMFS=early/' /etc/default/intel-microcode
fi
if [ -f /etc/default/amd64-microcode ]; then
    sed -i 's/^#\?AMD64UCODE_INITRAMFS=.*/AMD64UCODE_INITRAMFS=early/' /etc/default/amd64-microcode
fi
update-initramfs -u -k all
rm -f /etc/initramfs-tools/conf.d/resume

# Root locked; Installer's Advanced mode is the only way to set a root
# password on a target.
passwd -l root 2>/dev/null || true

# openssh-server's postinst enables sshd by default (on Debian 13, via the
# socket rather than the service); disable both so sshd only runs via
# vos-sshdebug.service.
systemctl disable ssh.service 2>/dev/null || true
systemctl disable ssh.socket 2>/dev/null || true

# Debian presets enable these on install. xfsprogs is there for mkfs/repair,
# not for a healer and weekly scrub on an ext4 root; nm-l2tp starts its own
# IPsec per connection; ModemManager is D-Bus activated when asked for,
# through the alias a plain disable would remove.
systemctl disable xfs_healer_start.service xfs_scrub_all.timer \
    strongswan-starter.service 2>/dev/null || true
rm -f /etc/systemd/system/multi-user.target.wants/ModemManager.service
# Started on demand: cups by its socket (and printer.target on hotplug),
# wpa_supplicant by NetworkManager, accounts-daemon over D-Bus. cups.path
# would start cupsd at every boot once its state file exists.
rm -f /etc/systemd/system/multi-user.target.wants/cups.service \
    /etc/systemd/system/multi-user.target.wants/cups.path \
    /etc/systemd/system/multi-user.target.wants/wpa_supplicant.service \
    /etc/systemd/system/graphical.target.wants/accounts-daemon.service
# Idle at boot otherwise: NFS client plumbing, a generic openvpn unit
# (NetworkManager starts its own), gpsd, avahi (its socket starts it), and a
# per-user PipeWire filter chain with no filters configured.
systemctl disable rpcbind.service rpcbind.socket nfs-client.target \
    openvpn.service gpsd.socket avahi-daemon.service 2>/dev/null || true
systemctl enable avahi-daemon.socket 2>/dev/null || true
systemctl --global disable filter-chain.service 2>/dev/null || true

# Live/raw marker — Installer strips this on --commit-setup.
mkdir -p /etc/vos
: > /etc/vos/live
if ! getent passwd vos-live >/dev/null; then
    useradd --system --create-home --home-dir /home/vos-live \\
        --shell /bin/bash --comment 'Vitruvian live/try persona' \\
        vos-live
    passwd -l vos-live
    for g in sudo video render input plugdev scanner lpadmin nexus; do
        getent group \$g >/dev/null && adduser vos-live \$g || true
    done
    # useradd does not preserve user.* xattrs (BEOS:TYPE); re-sync skel with cp to keep Tracker's New menu.
    cp -a --preserve=all /etc/skel/. /home/vos-live/
    chown -R vos-live:vos-live /home/vos-live/
fi
# vos_login needs /dev/nexus for the pre-auth chain.
getent group nexus >/dev/null && \\
    getent passwd vos_login >/dev/null && \\
    adduser vos_login nexus >/dev/null 2>&1 || true

# Janus owns tty1's DRM VT for the graphical pre-auth chain; a getty on
# tty1 (autologin or not) would give vos-live / vos_login a shell before
# authentication whenever the graphical plane is not covering it.
# getty@tty2 stays enabled in postinst for recovery.
systemctl mask getty@tty1.service 2>/dev/null || true

# Mask units that are noisy on QEMU / Vitruvian and provide no value:
# Masked: systemd-ssh-generator (AF_VSOCK noise), serial-getty@ttyS0 (absent on some hypervisors),
# and kernel pseudo-FS mount units this kernel does not expose.

for _u in \\
    systemd-ssh-generator.service \\
    serial-getty@ttyS0.service \\
    dev-hugepages.mount \\
    dev-mqueue.mount \\
    sys-fs-fuse-connections.mount \\
    sys-kernel-config.mount \\
    sys-kernel-debug.mount \\
    sys-kernel-tracing.mount \\
    ctrl-alt-del.target; do
    systemctl mask \"\$_u\" 2>/dev/null || true
done

# Only the live ISO boots ro via cmdline; installed-like images need systemd-remount-fs to bring root rw.
if [ \"$_live\" = 1 ]; then
    systemctl mask systemd-remount-fs.service 2>/dev/null || true
else
    systemctl unmask systemd-remount-fs.service 2>/dev/null || true
fi

# Generators run before any unit exists, so masking the .service above
# never stops this one; systemd.generator(7) masks it via symlink.
mkdir -p /etc/systemd/system-generators
ln -sf /dev/null /etc/systemd/system-generators/systemd-ssh-generator" || die "_common_chroot_setup chroot bash-c failed"

    # Build-time trade; every image path passes here so it never ships.
    sudo rm -f "$_mnt/etc/dpkg/dpkg.cfg.d/vos-build-unsafe-io" \
        "$_mnt/etc/apt/preferences.d/vos-own-build" \
        "$_mnt/etc/apt/preferences.d/vos-local" \
        "$_mnt/etc/apt/sources.list.d/vos-local.list"
    sudo sh -c 'rm -f "$1"/var/lib/apt/lists/_localdeb_* "$1"/var/lib/apt/lists/_tmp_*' _ "$_mnt"
}

# Last step before sealing: strip per-machine identity so no two installs share it,
# and stage the unit that regenerates host keys before sshd on every boot path.
# A disk image is an installed root: record its root fs as the Installer
# does, so upgrades recognise it and set GRUB up for the right driver.
_mark_installed_root() {
    sudo mkdir -p "$1/etc/vos"
    printf '%s\n' "$2" | sudo tee "$1/etc/vos/root-fstype" >/dev/null
}

_seal_machine_identity() {
    _sr="$1"
    sudo tee "$_sr/etc/systemd/system/vos-ssh-hostkeys.service" >/dev/null <<'KEYEOF'
[Unit]
Description=Generate missing SSH host keys
DefaultDependencies=no
After=local-fs.target
Before=ssh.service ssh.socket sshd.service vos-sshdebug.service
ConditionFileIsExecutable=/usr/bin/ssh-keygen

[Service]
Type=oneshot
RemainAfterExit=yes
ExecStart=/usr/bin/ssh-keygen -A

[Install]
WantedBy=ssh.service ssh.socket
KEYEOF
    sudo chmod 0644 "$_sr/etc/systemd/system/vos-ssh-hostkeys.service"
    for _t in ssh.service ssh.socket; do
        sudo mkdir -p "$_sr/etc/systemd/system/$_t.wants"
        sudo ln -sf /etc/systemd/system/vos-ssh-hostkeys.service \
            "$_sr/etc/systemd/system/$_t.wants/vos-ssh-hostkeys.service"
    done
    sudo mkdir -p "$_sr/etc/systemd/system/vos-sshdebug.service.wants"
    sudo ln -sf /etc/systemd/system/vos-ssh-hostkeys.service \
        "$_sr/etc/systemd/system/vos-sshdebug.service.wants/vos-ssh-hostkeys.service"

    sudo rm -f "$_sr"/etc/ssh/ssh_host_*
    sudo rm -f "$_sr/etc/machine-id" "$_sr/var/lib/dbus/machine-id" \
        "$_sr/var/lib/systemd/random-seed"
    sudo touch "$_sr/etc/machine-id"
    sudo chmod 0444 "$_sr/etc/machine-id"
    if [ -d "$_sr/var/lib/dbus" ]; then
        sudo ln -s /etc/machine-id "$_sr/var/lib/dbus/machine-id"
    fi
    # Build-only apt config, re-added per build by chroot_mount_deb_cache.
    sudo rm -f "$_sr/etc/apt/apt.conf.d/99-keep-debs" \
        "$_sr/etc/apt/apt.conf.d/90-vos-gzip-indexes"
}

_debug_ssh_setup() {
    # Stage the opt-in debug SSH path: vos-sshdebug.service, inert unless the Debug GRUB entry sets
    # vitruvian.sshdebug. Shipped from staging since the vos deb carries it only when built Debug.
    local _chroot="$1"
    chroot_isolated "$_chroot" /bin/bash -eux <<'SSHEOF'
export DEBIAN_FRONTEND=noninteractive
mkdir -p /root/.ssh
chmod 0700 /root/.ssh
chown root:root /root/.ssh
mkdir -p /etc/systemd/system
cat > /etc/systemd/system/vos-sshdebug.service <<'EOF'
[Unit]
Description=Vitruvian debug SSH (opt-in via vitruvian.sshdebug on the kernel cmdline)
ConditionKernelCommandLine=vitruvian.sshdebug
After=network.target

[Service]
Type=oneshot
RemainAfterExit=yes
# vos-install-helper generates host keys on the target at install time, so
# this is a fallback for keys removed since
ExecStartPre=/usr/bin/ssh-keygen -A
# The drop-in and live passwords exist only for this boot; a root password the user set is left alone.
ExecStartPre=/bin/sh -c 'mkdir -p /etc/ssh/sshd_config.d; printf "PermitRootLogin yes\nPasswordAuthentication yes\nPermitEmptyPasswords no\n" > /etc/ssh/sshd_config.d/debug.conf; if passwd -S root | grep -q "^root L"; then echo root:live | chpasswd; touch /run/vos-sshdebug-rootpw; fi; if getent passwd vos-live >/dev/null; then echo vos-live:live | chpasswd; fi'
# ssh.service is canonical (sshd.service is its alias); trying the alias
# too makes unit-name drift a loud failure instead of a silent no-op.
ExecStart=/bin/sh -c '/usr/bin/systemctl start ssh.service || /usr/bin/systemctl start sshd.service'
ExecStopPost=/bin/sh -c 'rm -f /etc/ssh/sshd_config.d/debug.conf; if [ -e /run/vos-sshdebug-rootpw ]; then passwd -l root; fi; if getent passwd vos-live >/dev/null; then passwd -l vos-live; fi'

[Install]
WantedBy=multi-user.target
EOF
chmod 0644 /etc/systemd/system/vos-sshdebug.service
chown root:root /etc/systemd/system/vos-sshdebug.service
# No "|| true": if the unit cannot be enabled the image must not build.
systemctl enable vos-sshdebug.service
# Config drift must fail the build, not the debug boot.
# sshd -t needs its privilege separation dir (runtime only) and a host key;
# the image ships no host keys, so generate throwaway ones and remove them.
if [ -x /usr/sbin/sshd ]; then
    _mkrun=0
    [ -d /run/sshd ] || { mkdir -p /run/sshd; _mkrun=1; }
    _mkkeys=0
    if ! ls /etc/ssh/ssh_host_*_key >/dev/null 2>&1; then
        ssh-keygen -A
        _mkkeys=1
    fi
    _rc=0
    /usr/sbin/sshd -t || _rc=$?
    [ "$_mkkeys" = 1 ] && rm -f /etc/ssh/ssh_host_*
    [ "$_mkrun" = 1 ] && rmdir /run/sshd
    [ "$_rc" = 0 ] || exit "$_rc"
fi
SSHEOF
}

create_raspberry() {
    _basedir="$1"
    _board="${2:-raspberry}"
    _board_arch="$(board_config "$_board" arch)"
    _deb_arch="$(arch_to_deb "$_board_arch")"
    _raw="$_basedir/output/vos-$_board.raw"
    _mnt="/mnt/vitruvian"
    _hostname="vitruvian"
    _user=""
    _pass=""
    _boot_size=$(board_config "$_board" boot_size_mb)
    _dtb_files=$(board_config "$_board" dtb_files)
    _board_pkgs="$(get_board_packages "$_board")"
    _kern_pkgs="$(printf '%s\n' $_board_pkgs | grep -E '^linux-(image|headers)-' | tr '\n' ' ')"
    _board_dev_pkgs="$(get_dev_packages "$_board_arch")"

    mkdir -p "$_basedir/output"

    log_step "Creating $(board_config "$_board" label) RAW image..."
    qemu-img create "$_raw" 6G

    _loop=$(sudo losetup --show -f -P "$_raw")
    log_info "Loop device: $_loop"
    trap '_loop_image_cleanup' EXIT INT TERM

    sudo parted --script "$_loop" mklabel msdos
    sudo parted --script "$_loop" mkpart primary fat32 4MiB "$_boot_size"MiB
    sudo parted --script "$_loop" set 1 boot on
    sudo parted --script "$_loop" mkpart primary ext4 "$_boot_size"MiB 100%
    sudo partprobe "$_loop"
    sudo udevadm settle

    _boot_part="${_loop}p1"
    _root_part="${_loop}p2"

    sudo mkfs.vfat -F32 "$_boot_part"
    sudo mkfs.ext4 -F -O ^ea_inode "$_root_part"

    # The SD card is mmcblk0 or mmcblk1 depending on the board and kernel
    # (mainline enumerates the Pi 4's SD as mmcblk1): name partitions by id.
    _root_partuuid=$(sudo blkid -s PARTUUID -o value "$_root_part")
    _root_fsuuid=$(sudo blkid -s UUID -o value "$_root_part")
    _boot_fsuuid=$(sudo blkid -s UUID -o value "$_boot_part")
    [ -n "$_root_partuuid" ] && [ -n "$_root_fsuuid" ] && [ -n "$_boot_fsuuid" ] \
        || die "could not read partition ids of $_loop"

    sudo mkdir -p "$_mnt"
    sudo mount "$_root_part" "$_mnt"
    sudo mkdir -p "$_mnt/boot/firmware"
    sudo mount "$_boot_part" "$_mnt/boot/firmware"

    : "${VOS_BASE_SUITE:=testing}"
    log_step "Bootstrapping Debian $VOS_BASE_SUITE ($_deb_arch) for $(board_config "$_board" label)..."
    # Same debootstrap cache the base chroot uses.
    _dbcache="$_basedir/deb/archives"
    mkdir -p "$_dbcache"
    sudo debootstrap --arch="$_deb_arch" --foreign --cache-dir="$_dbcache" \
        --include=ca-certificates \
        "$VOS_BASE_SUITE" "$_mnt" http://deb.debian.org/debian

    sudo mount --bind /dev "$_mnt/dev"
    sudo mount --bind /proc "$_mnt/proc"
    sudo mount --bind /sys "$_mnt/sys"
    sudo cp -L /etc/resolv.conf "$_mnt/etc/resolv.conf"

    qemu_inject "$_mnt" "$_board_arch"
    log_step "Running debootstrap second stage..."
    chroot_isolated "$_mnt" /debootstrap/debootstrap --second-stage
    # Second stage unmounts /proc and /sys; systemd >= 262 postinsts then fail.
    for _m in dev proc sys; do
        mountpoint -q "$_mnt/$_m" || sudo mount --bind "/$_m" "$_mnt/$_m"
    done
    # Downloads stay on the host; debs plus installed system would not fit.
    sudo mkdir -p "$_mnt/var/cache/apt/archives"
    sudo mount --bind "$_dbcache" "$_mnt/var/cache/apt/archives"

    # apt needs the /usr/lib/ssl/cert.pem symlink; a copied bundle lacks it.
    sudo chroot "$_mnt" test -s /usr/lib/ssl/cert.pem \
        || die "no usable CA trust in $_mnt (/usr/lib/ssl/cert.pem missing): the https VOS repo cannot verify"

    if ls "$_basedir"/*.deb >/dev/null 2>&1; then
        sudo mkdir -p "$_mnt/localdeb"
        image_copy_localdebs "$_basedir" "$_mnt/localdeb/"
    fi

    # debootstrap writes a main-only sources.list, but raspi-firmware and
    # several u-boot variants live in contrib/non-free/non-free-firmware.
    sudo tee "$_mnt/etc/apt/sources.list" >/dev/null <<APTSRC
deb http://deb.debian.org/debian $VOS_BASE_SUITE main contrib non-free non-free-firmware
deb http://deb.debian.org/debian $VOS_BASE_SUITE-updates main contrib non-free non-free-firmware
deb http://security.debian.org/debian-security $VOS_BASE_SUITE-security main contrib non-free non-free-firmware
APTSRC

    vos_repo_source "$_mnt"
    vos_localdeb_source "$_mnt" /localdeb

    # Opt-in unsafe I/O for the disposable rootfs; removed again by
    # _common_chroot_setup so it never ships.
    if [ "${VOS_UNSAFE_IO:-0}" = 1 ]; then
        sudo install -d -m 755 "$_mnt/etc/dpkg/dpkg.cfg.d"
        printf 'force-unsafe-io\n' | sudo tee "$_mnt/etc/dpkg/dpkg.cfg.d/vos-build-unsafe-io" >/dev/null
    fi

    log_step "Configuring system..."
    # set -e: bash -c returns the status of its LAST command, so the old
    # one-line form returned the trailing if-block and hid apt failures.
    sudo chroot "$_mnt" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "set -e
apt update
# apt downgrades an unreachable source to a warning: retry a transient miss.
if [ -f /etc/apt/sources.list.d/vitruvian.sources ]; then
    for _ in 1 2 3; do
        apt-cache policy | grep -q $VOS_REPO_HOST && break
        sleep 30
        apt update || true
    done
fi
# apt downgrades an unreachable source to a warning, so prove the repo
# resolved a candidate instead of shipping without VitruvianOS.
if [ -f /etc/apt/sources.list.d/vitruvian.sources ]; then
    apt-cache policy | grep -q $VOS_REPO_HOST || {
        echo refusing-empty-vos-repo >&2
        echo VitruvianOS repo is configured but unusable: refusing to build a board image with no VitruvianOS packages in it. >&2
        exit 1
    }
fi
apt-get install -y --download-only --no-install-recommends $_board_pkgs \$(ls /localdeb/*.deb 2>/dev/null)" \
        || die "raspberry chroot bash-c failed"
    if [ "${VOS_NATIVE_UNPACK:-0}" = 1 ]; then
        # Unpack with the host dpkg (no emulation); configure stays in-chroot.
        # A bulk unpack cannot express apt-planned removals for Conflicts
        # (initramfs-tools vs dracut on testing), so any failure falls back
        # to the emulated apt install, which absorbs the partial unpack.
        _native_ok=0
        sudo mkdir -p "$_mnt/etc/initramfs-tools/conf.d"
        echo RESUME=none | sudo tee "$_mnt/etc/initramfs-tools/conf.d/resume" >/dev/null
        if native_pkg_unpack "$_mnt" \
           && chroot_isolated "$_mnt" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "set -e
dpkg --configure -a
rm -rf /localdeb
# apt's package caches would otherwise ship in the image.
apt-get clean
# Purge the build-only -dev packages (see create_iso); dkms keeps what it needs.
for _p in $_board_dev_pkgs libpwquality-dev; do apt-mark auto \"\$_p\" >/dev/null 2>&1 || true; done
apt-get autoremove -y --purge"; then
            _native_ok=1
        else
            log_warn "native unpack path failed — falling back to emulated apt install"
        fi
    fi
    if [ "${_native_ok:-0}" = 0 ]; then
    chroot_isolated "$_mnt" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "set -e
# Before anything builds an initramfs: /proc/swaps would hand it the build host's swap.
mkdir -p /etc/initramfs-tools/conf.d
echo RESUME=none > /etc/initramfs-tools/conf.d/resume
# nexus-dkms refuses to unpack until the kernel headers are installed.
apt-get install -y --no-install-recommends $_kern_pkgs
apt-get install -y --no-install-recommends $_board_pkgs
if ls /localdeb/*.deb >/dev/null 2>&1; then
    apt-get install -y --no-install-recommends --reinstall /localdeb/*.deb
    for _d in /localdeb/*.deb; do _n=\$(dpkg-deb -f \$_d Package); [ \"\$(dpkg-query -W -f='\${Version}' \$_n 2>/dev/null)\" = \"\$(dpkg-deb -f \$_d Version)\" ] || { echo \"local deb \$_n is not installed at its own version\" >&2; exit 1; }; done
fi
rm -rf /localdeb
# apt's package caches would otherwise ship in the image.
apt-get clean
# Purge the build-only -dev packages (see create_iso); dkms keeps what it needs.
for _p in $_board_dev_pkgs libpwquality-dev; do apt-mark auto \"\$_p\" >/dev/null 2>&1 || true; done
apt-get autoremove -y --purge" || die "raspberry chroot bash-c failed"
    fi

    # Prove the firmware landed; the board cannot boot without it.
    for _fw in start4.elf fixup4.dat; do
        [ -f "$_mnt/boot/firmware/$_fw" ] \
            || die "board firmware missing after install: $_fw (image would not boot)"
    done

    _common_chroot_setup "$_mnt" "$_hostname" "$_user" "$_pass" 0 \
        || die "_common_chroot_setup failed"

    # Boards have no boot menu for a Debug entry, so a VOS_SSHDEBUG build puts vitruvian.sshdebug
    # on the fixed cmdline, making a headless board reachable over SSH and verbose at boot.
    _sshdebug=0
    if [ -f "$_basedir/buildconfig.conf" ]; then
        . "$_basedir/buildconfig.conf"
        [ "${VOS_SSHDEBUG:-0}" = 1 ] && _sshdebug=1
    fi
    _rpi_cmdline_tail="quiet splash loglevel=3 fsck.mode=auto fsck.repair=preen"
    if [ "$_sshdebug" = 1 ]; then
        _debug_ssh_setup "$_mnt" || die "_debug_ssh_setup failed"
        _rpi_cmdline_tail="systemd.show_status=true vitruvian.sshdebug fsck.mode=auto fsck.repair=preen"
    fi

    _kver=$(ls "$_mnt/lib/modules" | head -n1)
    log_info "Kernel version: $_kver"

    log_step "Copying device trees..."
    for _dtb in $_dtb_files; do
        # trixie: /usr/lib/linux-image-<kver>/; testing: modules/<kver>/dtb/.
        _dtb_path="$_mnt/usr/lib/linux-image-$_kver/$_dtb"
        [ -f "$_dtb_path" ] || _dtb_path="$_mnt/usr/lib/modules/$_kver/dtb/$_dtb"
        if [ -f "$_dtb_path" ]; then
            sudo cp "$_dtb_path" "$_mnt/boot/firmware/"
            log_info "  copied $_dtb"
        else
            log_warn "  dtb not found: $_dtb_path"
        fi
    done

    log_step "Writing RPi boot config..."
    if [ "$_board_arch" = "arm64" ]; then
        sudo sh -c "cat > '$_mnt/boot/firmware/config.txt'" <<'RPICFG'
[all]
arm_64bit=1
kernel=vmlinuz
initramfs initrd.img followkernel
disable_overscan=1
hdmi_drive=2
dtoverlay=vc4-kms-v3d
enable_uart=1
RPICFG
    else
        sudo sh -c "cat > '$_mnt/boot/firmware/config.txt'" <<'RPICFG32'
[all]
kernel=zImage
initramfs initrd.img followkernel
disable_overscan=1
hdmi_drive=2
dtoverlay=vc4-kms-v3d
enable_uart=1

[pi1]
kernel=kernel.img
initramfs initrd.img followkernel

[pi2]
kernel=kernel7.img
initramfs initrd.img followkernel

[pi3]
kernel=kernel8.img
initramfs initrd.img followkernel

[pi0]
kernel=kernel.img
initramfs initrd.img followkernel
RPICFG32
    fi

    sudo sh -c "cat > '$_mnt/boot/firmware/cmdline.txt'" <<CMDLINE
root=PARTUUID=$_root_partuuid rootfstype=ext4 rw rootwait console=serial0,115200 console=ttyS1,115200 console=tty1 $_rpi_cmdline_tail
CMDLINE

    log_step "Copying kernel and initrd to boot firmware..."
    sudo cp "$_mnt/boot/vmlinuz-$_kver" "$_mnt/boot/firmware/vmlinuz"
    sudo cp "$_mnt/boot/initrd.img-$_kver" "$_mnt/boot/firmware/initrd.img"

    sudo sh -c "cat > '$_mnt/etc/fstab'" <<FSTAB
UUID=$_root_fsuuid  /               ext4  defaults,noatime  0 1
UUID=$_boot_fsuuid  /boot/firmware  vfat  defaults          0 2
FSTAB

    _mark_installed_root "$_mnt" ext4
    _seal_machine_identity "$_mnt"
    qemu_eject "$_mnt" "$_board_arch"

    _loop_image_cleanup
    trap - EXIT INT TERM

    blob_manifest_emit "$_basedir/output" "$_raw" "$_board" "$_board_arch" \
        "bake build --image-type=$_board"

    log_info "$(board_config "$_board" label) image created: $_raw"
    log_info "Write to SD card: dd if=$_raw of=/dev/sdX bs=4M status=progress"
}

# Provenance of the directory the boot blobs are read from: sets
# _blob_kind and _blob_src for blob_manifest_record.
_blob_source() {
    if [ "$1" = "$_basedir/firmware/$_board" ]; then
        _blob_kind="hand-placed"
        _blob_src="firmware/$_board/"
    else
        _blob_kind="debian"
        _blob_src="staged from the image rootfs"
        [ -n "$_variants" ] && _blob_src="$_blob_src /usr/lib/u-boot/$_variants"
        _bm_extra="$(board_config "$_board" extra_pkgs 2>/dev/null)"
        [ -n "$_bm_extra" ] && _blob_src="$_blob_src (Debian ${VOS_BASE_SUITE:-testing}: $_bm_extra)"
    fi
    return 0
}

# Flash the board's boot blobs and file the blob manifest for the image:
# this is where blobs are injected, so this is what the manifest records —
# one blob-manifest.json per image that injects (name, source_kind, source,
# licence_status), written beside the image in output/ with its sha256
# sidecar.
# Reads the create_uboot_board state: _basedir, _board, _raw, _loop,
# _part_fmt, _part_start_mib, _spl_off, _uboot_off, _uboot_stage,
# _uboot_fat, _fat_chain_ok, _board_arch. Returns 1 when a board that
# declares a bootloader got none — the caller cleans the loop down.
flash_bootloader() {
    log_step "Flashing U-Boot/SPL..."

    # A hand-placed firmware/<board>/ still wins: some SoCs need vendor blobs
    # Debian does not ship (e.g. amlogic's FIP-signed image). Otherwise use
    # what was staged from the rootfs above.
    _uboot_dir="$_basedir/firmware/$_board"
     if [ ! -d "$_uboot_dir" ]; then
         if [ -n "$_uboot_stage" ]; then
             _uboot_dir="$_uboot_stage"
         else
             # No staged blobs either: give the pinned-upstream assembler a
             # destination (licheerv/D1 ships no u-boot in Debian).
             mkdir -p "$_uboot_dir"
         fi
     fi
     # Contract provenance, from the directory the blobs are read from;
     # fip_assemble below overrides it with the pinned upstream.
     _blob_source "$_uboot_dir"
     # Some SoCs need a FIP-signed blob Debian cannot provide; assemble it
     # from the pinned upstream when it is missing.
     if [ -n "$(board_config "$_board" spl_blob 2>/dev/null)" ] && \
        [ ! -f "$_uboot_dir/$(board_config "$_board" spl_blob)" ]; then
         # Dispatch to the assembler for this board's SoC family.
         [ "$(board_config "$_board" fip_assemble 2>/dev/null)" = "1" ] || {
             [ -n "$_uboot_dir" ] || _uboot_dir="(unset)"
             die "no U-Boot blobs for $_board: firmware/$_board absent and rootfs staging empty (boards.sh extra_pkgs: $(board_config "$_board" extra_pkgs 2>/dev/null); Debian pkg installed?)"
         }
         # image.sh is sourced by bake.sh, so $0 is not the source tree; the helper is 1-2 levels up.
         _fip_helper=""
         for _fip_dir in "$_basedir" "$_basedir/.." "$_basedir/../.."; do
             if [ -f "$_fip_dir/build/scripts/lib/fip.sh" ]; then
                 _fip_helper="$_fip_dir/build/scripts/lib/fip.sh"
                 break
             fi
         done
         [ -n "$_fip_helper" ] || _fip_helper="$(dirname "$0")/fip.sh"
         [ -f "$_fip_helper" ] || die "FIP helper not found (tried $_basedir, $_basedir/.., $_basedir/../.., dirname \"\$0\")"
         # shellcheck disable=SC1090
         . "$_fip_helper"
        [ -n "$_uboot_dir" ] || die "FIP assembly for $_board: no destination dir (firmware/$_board and rootfs staging both empty)"
        case "$_board" in
            amlogic)
                log_step "Assembling Amlogic FIP blob..."
                if ! fip_amlogic_assemble "$_uboot_dir" "${VOS_FIP_CACHE:-$HOME/.cache/vos-fip}"; then
                    log_error "FIP assembly failed (pinned hardkernel/u-boot $FIP_UBOOT_SHA)."
                    log_error "Requires gcc-aarch64-linux-gnu and gcc-arm-none-eabi."
                    die "Cannot assemble FIP blob for $_board (pinned $FIP_UBOOT_SHA)"
                fi
                _blob_kind="assemble"
                _blob_src="fip.sh assembled at image build time from $FIP_UBOOT_REPO tag $FIP_UBOOT_TAG commit $FIP_UBOOT_SHA (boards.sh: fip_assemble=1)"
                ;;
            licheerv)
                log_step "Assembling Allwinner D1 (LicheeRV) FIP blob..."
                if ! fip_licheerv_assemble "$_uboot_dir" "${VOS_FIP_CACHE:-$HOME/.cache/vos-fip}"; then
                    log_error "FIP assembly failed (pinned smaeul/u-boot $FIP_LICHEERV_UBOOT_SHA)."
                    log_error "Requires gcc-riscv64-linux-gnu and device-tree-compiler."
                    die "Cannot assemble FIP blob for $_board (pinned $FIP_LICHEERV_UBOOT_SHA)"
                fi
                _blob_kind="assemble"
                _blob_src="fip.sh assembled at image build time from $FIP_LICHEERV_UBOOT_REPO branch $FIP_LICHEERV_UBOOT_BRANCH commit $FIP_LICHEERV_UBOOT_SHA (boards.sh: fip_assemble=1)"
                ;;
            *)
                die "FIP assembly not implemented for board: $_board"
                ;;
        esac
    fi

    # Per-SoC blob choice, not guessable: a first-match order picks the bare
    # u-boot.bin on sunxi, which no BootROM can load. Boards name their blobs
    # via boards.sh's spl_blob/uboot_blob fields.
    _spl_blob="$(board_config "$_board" spl_blob)"
    _uboot_blob="$(board_config "$_board" uboot_blob)"
    _part_start_sectors=$(( ${_part_start_mib:-4} * 2048 ))
    _flashed=0

    # Refuse blobs reaching the first partition or, on GPT, LBA 0-33: a
    # sector-1 write passes the partition check and still kills the table.
    _flash_blob() {
        _bf="$1"; _boff="$2"; _what="$3"
        [ -n "$_bf" ] || return 0
        if [ ! -f "$_uboot_dir/$_bf" ]; then
            log_warn "  $_what blob '$_bf' not present in $_uboot_dir"
            return 1
        fi
        if [ "$_part_fmt" = "gpt" ] && [ "$_boff" -lt 34 ]; then
            log_error "  $_what '$_bf' at sector $_boff lands in the GPT"
            log_error "  metadata area (LBA 0-33); refusing."
            return 1
        fi
        _bsz=$(stat -c %s "$_uboot_dir/$_bf")
        _bend=$(( _boff + (_bsz + 511) / 512 ))
        if [ "$_bend" -gt "$_part_start_sectors" ]; then
            log_error "  $_what '$_bf' ($_bsz bytes at sector $_boff) would overrun"
            log_error "  the partition start at sector $_part_start_sectors; refusing."
            return 1
        fi
        sudo dd if="$_uboot_dir/$_bf" of="$_loop" bs=512 seek="$_boff" conv=notrunc status=none
        log_info "  $_what written at sector $_boff ($_bsz bytes, from $_bf)"
        blob_manifest_record "$_bf" "$_blob_kind" "$_blob_src" "unverified" "$_boff"
        _flashed=$(( _flashed + 1 ))
        return 0
    }

    if [ -n "$_uboot_dir" ] && [ -d "$_uboot_dir" ]; then
        if [ "$_uboot_fat" = 1 ]; then
            # FS-mode boards: the chain was copied to the FAT partition.
            if [ "$_fat_chain_ok" = 1 ]; then
                log_info "  U-Boot chain placed as FAT boot files (AM62x FS mode)"
                _flashed=$(( _flashed + 1 ))
            else
                log_warn "  no tiboot3.bin available for FAT boot placement"
            fi
        else
            _flash_blob "$_spl_blob"   "$_spl_off"   "SPL"    || true
            _flash_blob "$_uboot_blob" "$_uboot_off" "U-Boot" || true
            if [ -f "$_uboot_dir/trust.bin" ]; then
                _flash_blob "trust.bin" $(( _uboot_off + 2048 )) "trust.bin" || true
            fi
        fi
    else
        log_warn "No U-Boot blobs available for $_board."
    fi

    # An unbootable image that exits 0 is worse than a failed build: it gets
    # published. Boards that declare a bootloader must actually get one.
    if [ "$(board_config "$_board" bootloader)" = "u-boot" ] && [ "$_flashed" -eq 0 ]; then
        log_error "No bootloader was written for '$_board'; this image cannot boot."
        log_error "Place the required blobs in $_basedir/firmware/$_board/ and rebuild."
        return 1
    fi

    blob_manifest_emit "$_basedir/output" "$_raw" "$_board" "$_board_arch" \
        "bake build --image-type=$_board"
}

create_uboot_board() {
    _basedir="$1"
    _board="$2"
    _board_arch="$(board_config "$_board" arch)"
    _deb_arch="$(arch_to_deb "$_board_arch")"
    _label=$(board_config "$_board" label)
    _part_fmt=$(board_config "$_board" partition_fmt)
    _boot_size=$(board_config "$_board" boot_size_mb)
    _root_fs=$(board_config "$_board" root_fs)
    _spl_off=$(board_config "$_board" spl_offset_sectors)
    _uboot_off=$(board_config "$_board" uboot_offset_sectors)
    _dtb_files=$(board_config "$_board" dtb_files)
    _board_pkgs="$(get_board_packages "$_board")"
    _board_dev_pkgs="$(get_dev_packages "$_board_arch")"

    _raw="$_basedir/output/vos-$_board.raw"
    _mnt="/mnt/vitruvian"
    _hostname="vitruvian"
    _user=""
    _pass=""

    mkdir -p "$_basedir/output"
    blob_manifest_reset

    # Need a blob source (package, fip_assemble or firmware/<board>/); fail
    # now rather than after hours of image build.
    if [ "$(board_config "$_board" bootloader)" = "u-boot" ]; then
        _spl_blob_chk="$(board_config "$_board" spl_blob 2>/dev/null)"
        _uboot_blob_chk="$(board_config "$_board" uboot_blob 2>/dev/null)"
        _variants_chk="${VOS_UBOOT_VARIANT:-$(board_config "$_board" uboot_variant 2>/dev/null)}"
        _extra_chk="$(board_config "$_board" extra_pkgs 2>/dev/null)"
        _fip_chk="$(board_config "$_board" fip_assemble 2>/dev/null)"
        if [ -z "$_variants_chk" ] && [ -z "$_extra_chk" ] \
            && [ "$_fip_chk" != "1" ] && [ ! -d "$_basedir/firmware/$_board" ]; then
            die "no U-Boot source for $_board: set uboot_variant/extra_pkgs, fip_assemble, or place blobs in $_basedir/firmware/$_board/ (boards.sh: spl_blob='$_spl_blob_chk' uboot_blob='$_uboot_blob_chk')"
        fi
    fi

    log_step "Creating $_label RAW image..."
    qemu-img create "$_raw" 6G

    _loop=$(sudo losetup --show -f -P "$_raw")
    log_info "Loop device: $_loop"
    trap '_loop_image_cleanup' EXIT INT TERM

    if [ "$_part_fmt" = "gpt" ]; then
        sudo parted --script "$_loop" mklabel gpt
    else
        sudo parted --script "$_loop" mklabel msdos
    fi
    # 16MiB gap: rockchip's u-boot.itb sits at sector 16384, and a 4MiB
    # partition start overlapped the bootloader area with the FAT filesystem.
    _part_start_mib=4
    [ "$(board_config "$_board" bootloader)" = "u-boot" ] && _part_start_mib=16
    # Typed bootloader partitions (JH7110 finds SPL by type GUID) take p1/p2;
    # boot and root shift to p3/p4.
    _spl_type_guid="$(board_config "$_board" spl_type_guid 2>/dev/null)"
    _uboot_type_guid="$(board_config "$_board" uboot_type_guid 2>/dev/null)"
    _boot_partnum=1
    _root_partnum=2
    if [ -n "$_spl_type_guid" ] && [ -n "$_uboot_type_guid" ] && [ "$_part_fmt" = "gpt" ]; then
        _spl_start_mib=$(( _spl_off / 2048 ))
        _uboot_start_mib=$(( _uboot_off / 2048 ))
        [ "$_uboot_start_mib" -gt "$_spl_start_mib" ] || die "uboot_offset_sectors must follow spl_offset_sectors"
        [ "$_uboot_start_mib" -lt "$_part_start_mib" ] || die "uboot partition would start at/after the boot partition"
        sudo parted --script "$_loop" mkpart primary "${_spl_start_mib}MiB" "${_uboot_start_mib}MiB"
        sudo parted --script "$_loop" mkpart primary "${_uboot_start_mib}MiB" "${_part_start_mib}MiB"
        _boot_partnum=3
        _root_partnum=4
        sudo parted --script "$_loop" mkpart primary fat32 "${_part_start_mib}MiB" "${_boot_size}MiB"
        sudo parted --script "$_loop" set 3 esp on
        sudo parted --script "$_loop" mkpart primary "$_root_fs" "${_boot_size}MiB" 100%
    else
        sudo parted --script "$_loop" mkpart primary fat32 "${_part_start_mib}MiB" "${_boot_size}MiB"
        if [ "$_part_fmt" = "gpt" ]; then
            sudo parted --script "$_loop" set 1 esp on
        else
            sudo parted --script "$_loop" set 1 boot on
        fi
        sudo parted --script "$_loop" mkpart primary "$_root_fs" "${_boot_size}MiB" 100%
    fi
    sudo partprobe "$_loop"
    sudo udevadm settle

    if [ -n "$_spl_type_guid" ] && [ -n "$_uboot_type_guid" ] && [ "$_part_fmt" = "gpt" ]; then
        _gpt_set_type_guid "$_loop" 1 "$_spl_type_guid" || die "failed to set SPL partition type GUID"
        _gpt_set_type_guid "$_loop" 2 "$_uboot_type_guid" || die "failed to set U-Boot partition type GUID"
        log_info "GPT: partition 1 type $_spl_type_guid (SPL), partition 2 type $_uboot_type_guid (U-Boot)"
    fi

    _boot_part="${_loop}p${_boot_partnum}"
    _root_part="${_loop}p${_root_partnum}"
    log_info "boot partition: $_boot_part (p${_boot_partnum}), root: $_root_part (p${_root_partnum})"

    sudo mkfs.vfat -F32 "$_boot_part"
    case "$_root_fs" in
        xfs)  sudo mkfs.xfs -f "$_root_part" ;;
        ext4) sudo mkfs.ext4 -F -O ^ea_inode "$_root_part" ;;
    esac

    sudo mkdir -p "$_mnt"
    sudo mount "$_root_part" "$_mnt"
    sudo mkdir -p "$_mnt/boot"
    sudo mount "$_boot_part" "$_mnt/boot"

    : "${VOS_BASE_SUITE:=testing}"
    log_step "Bootstrapping Debian $VOS_BASE_SUITE ($_deb_arch) for $_label..."
    # Reuse the tree's debootstrap cache; see create_raspberry for why.
    _dbcache="$_basedir/deb/archives"
    mkdir -p "$_dbcache"
    sudo debootstrap --arch="$_deb_arch" --foreign --cache-dir="$_dbcache" \
        --include=ca-certificates \
        "$VOS_BASE_SUITE" "$_mnt" http://deb.debian.org/debian

    sudo mount --bind /dev "$_mnt/dev"
    sudo mount --bind /proc "$_mnt/proc"
    sudo mount --bind /sys "$_mnt/sys"
    sudo cp -L /etc/resolv.conf "$_mnt/etc/resolv.conf"

    qemu_inject "$_mnt" "$_board_arch"
    log_step "Running debootstrap second stage..."
    chroot_isolated "$_mnt" /debootstrap/debootstrap --second-stage
    # Second stage unmounts /proc and /sys; systemd >= 262 postinsts then fail.
    for _m in dev proc sys; do
        mountpoint -q "$_mnt/$_m" || sudo mount --bind "/$_m" "$_mnt/$_m"
    done
    # Downloads stay on the host; debs plus installed system would not fit.
    sudo mkdir -p "$_mnt/var/cache/apt/archives"
    sudo mount --bind "$_dbcache" "$_mnt/var/cache/apt/archives"

    # apt needs the /usr/lib/ssl/cert.pem symlink; a copied bundle lacks it.
    sudo chroot "$_mnt" test -s /usr/lib/ssl/cert.pem \
        || die "no usable CA trust in $_mnt (/usr/lib/ssl/cert.pem missing): the https VOS repo cannot verify"

    if ls "$_basedir"/*.deb >/dev/null 2>&1; then
        sudo mkdir -p "$_mnt/localdeb"
        image_copy_localdebs "$_basedir" "$_mnt/localdeb/"
    fi

    # Same sources.list fix as create_raspberry.
    sudo tee "$_mnt/etc/apt/sources.list" >/dev/null <<APTSRC
deb http://deb.debian.org/debian $VOS_BASE_SUITE main contrib non-free non-free-firmware
deb http://deb.debian.org/debian $VOS_BASE_SUITE-updates main contrib non-free non-free-firmware
deb http://security.debian.org/debian-security $VOS_BASE_SUITE-security main contrib non-free non-free-firmware
APTSRC

    vos_repo_source "$_mnt"
    vos_localdeb_source "$_mnt" /localdeb

    # Opt-in unsafe I/O for the build only; see create_raspberry for why.
    if [ "${VOS_UNSAFE_IO:-0}" = 1 ]; then
        sudo install -d -m 755 "$_mnt/etc/dpkg/dpkg.cfg.d"
        printf 'force-unsafe-io\n' | sudo tee "$_mnt/etc/dpkg/dpkg.cfg.d/vos-build-unsafe-io" >/dev/null
    fi

    log_step "Configuring $_label system..."
    sudo chroot "$_mnt" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "set -e
apt update
# apt downgrades an unreachable source to a warning: retry a transient miss.
if [ -f /etc/apt/sources.list.d/vitruvian.sources ]; then
    for _ in 1 2 3; do
        apt-cache policy | grep -q $VOS_REPO_HOST && break
        sleep 30
        apt update || true
    done
fi
# See create_raspberry: prove the VOS repo actually resolved a candidate.
if [ -f /etc/apt/sources.list.d/vitruvian.sources ]; then
    apt-cache policy | grep -q $VOS_REPO_HOST || {
        echo refusing-empty-vos-repo >&2
        echo VitruvianOS repo is configured but unusable: refusing to build a board image with no VitruvianOS packages in it. >&2
        exit 1
    }
fi
apt-get install -y --download-only --no-install-recommends $_board_pkgs u-boot-menu \$(ls /localdeb/*.deb 2>/dev/null)" \
        || die "uboot chroot bash-c failed"
    if [ "${VOS_NATIVE_UNPACK:-0}" = 1 ]; then
        # Same native unpack and fallback as create_raspberry.
        _native_ok=0
        sudo mkdir -p "$_mnt/etc/initramfs-tools/conf.d"
        echo RESUME=none | sudo tee "$_mnt/etc/initramfs-tools/conf.d/resume" >/dev/null
        if native_pkg_unpack "$_mnt" \
           && chroot_isolated "$_mnt" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "set -e
dpkg --configure -a
rm -rf /localdeb
# apt's package caches would otherwise ship in the image.
apt-get clean
# Purge the build-only -dev packages (see create_iso); dkms keeps what it needs.
for _p in $_board_dev_pkgs libpwquality-dev; do apt-mark auto \"\$_p\" >/dev/null 2>&1 || true; done
apt-get autoremove -y --purge"; then
            _native_ok=1
        else
            log_warn "native unpack path failed — falling back to emulated apt install"
        fi
    fi
    if [ "${_native_ok:-0}" = 0 ]; then
    chroot_isolated "$_mnt" /usr/bin/env $CHROOT_PROXY DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 /bin/bash -c "set -e
# Before anything builds an initramfs: /proc/swaps would hand it the build host's swap.
mkdir -p /etc/initramfs-tools/conf.d
echo RESUME=none > /etc/initramfs-tools/conf.d/resume
apt-get install -y --no-install-recommends $_board_pkgs u-boot-menu
if ls /localdeb/*.deb >/dev/null 2>&1; then
    apt-get install -y --no-install-recommends --reinstall /localdeb/*.deb
    for _d in /localdeb/*.deb; do _n=\$(dpkg-deb -f \$_d Package); [ \"\$(dpkg-query -W -f='\${Version}' \$_n 2>/dev/null)\" = \"\$(dpkg-deb -f \$_d Version)\" ] || { echo \"local deb \$_n is not installed at its own version\" >&2; exit 1; }; done
fi
rm -rf /localdeb
# apt's package caches would otherwise ship in the image.
apt-get clean
# Purge the build-only -dev packages (see create_iso); dkms keeps what it needs.
for _p in $_board_dev_pkgs libpwquality-dev; do apt-mark auto \"\$_p\" >/dev/null 2>&1 || true; done
apt-get autoremove -y --purge" || die "uboot chroot bash-c failed"
    fi

    _common_chroot_setup "$_mnt" "$_hostname" "$_user" "$_pass" 0 \
        || die "_common_chroot_setup failed"

    # No boot menu on boards: a VOS_SSHDEBUG build bakes sshdebug into the
    # cmdline, as create_raspberry does. Normal images get no debug sshd.
    _sshdebug=0
    _append_tail="quiet splash fsck.mode=auto fsck.repair=preen"
    if [ -f "$_basedir/buildconfig.conf" ]; then
        . "$_basedir/buildconfig.conf"
        [ "${VOS_SSHDEBUG:-0}" = 1 ] && _sshdebug=1
    fi
    if [ "$_sshdebug" = 1 ]; then
        _debug_ssh_setup "$_mnt" || die "_debug_ssh_setup failed"
        _append_tail="ignore_loglevel systemd.show_status=true vitruvian.sshdebug fsck.mode=auto fsck.repair=preen"
    fi

    _kver=$(ls "$_mnt/lib/modules" | head -n1)
    log_info "Kernel version: $_kver"

    log_step "Copying device trees..."
    sudo mkdir -p "$_mnt/boot/dtbs"
    # dtb_all=<vendor> ships that whole vendor directory, not just
    # dtb_files; boot_dtb below still pins this board's own DTB.
    _dtb_all="$(board_config "$_board" dtb_all 2>/dev/null)"
    if [ -n "$_dtb_all" ]; then
        _dtb_all_src=""
        for _cand in \
            "$_mnt/usr/lib/linux-image-$_kver/$_dtb_all" \
            "$_mnt/usr/lib/modules/$_kver/dtb/$_dtb_all"; do
            if [ -d "$_cand" ]; then
                _dtb_all_src="$_cand"
                break
            fi
        done
        if [ -n "$_dtb_all_src" ]; then
            sudo mkdir -p "$_mnt/boot/dtbs/$_dtb_all"
            sudo cp -a "$_dtb_all_src/." "$_mnt/boot/dtbs/$_dtb_all/"
            log_info "  copied all $_dtb_all DTBs ($(find "$_dtb_all_src" -name '*.dtb' | wc -l) files)"
        else
            log_warn "  dtb directory not found: $_dtb_all (tried linux-image-$_kver and modules/$_kver/dtb)"
        fi
    fi
    for _dtb in $_dtb_files; do
        # trixie: /usr/lib/linux-image-<ver>/... (signed image pkg).
        # testing (Debian 14 packaging): /usr/lib/modules/<ver>/dtb/...
        _dtb_path=""
        for _cand in \
            "$_mnt/usr/lib/linux-image-$_kver/$_dtb" \
            "$_mnt/usr/lib/modules/$_kver/dtb/$_dtb"; do
            if [ -f "$_cand" ]; then
                _dtb_path="$_cand"
                break
            fi
        done
        if [ -n "$_dtb_path" ]; then
            _dtb_dir=$(dirname "$_dtb")
            sudo mkdir -p "$_mnt/boot/dtbs/$_dtb_dir"
            sudo cp "$_dtb_path" "$_mnt/boot/dtbs/$_dtb"
            log_info "  copied $_dtb"
        else
            log_warn "  dtb not found: $_dtb (tried linux-image-$_kver and modules/$_kver/dtb)"
        fi
    done

    log_step "Writing U-Boot extlinux config..."
    # Console, root device and DTB come from board_config; the defaults are
    # the old Rockchip template (ttyS2 at 1.5 Mbaud, mmcblk0p2).
    _ext_console="$(board_config "$_board" console 2>/dev/null)"
    [ -n "$_ext_console" ] || _ext_console="ttyS2,1500000"
    _ext_rootdev="$(board_config "$_board" rootdev 2>/dev/null)"
    if [ -n "$_ext_rootdev" ]; then
        # Board names the SD/eMMC device itself (e.g. BeaglePlay mmc1).
        _ext_bootdev="$(printf '%s' "$_ext_rootdev" | sed 's/p[0-9][0-9]*$/p1/')"
    else
        _ext_bootdev="/dev/mmcblk0p${_boot_partnum}"
        _ext_rootdev="/dev/mmcblk0p${_root_partnum}"
    fi
    _boot_dtb="$(board_config "$_board" boot_dtb 2>/dev/null)"
    _fdt_line=""
    [ -n "$_boot_dtb" ] && _fdt_line="    fdt /dtbs/$_boot_dtb"
    # FAT is small and has no symlinks: reference the versioned kernel/initrd directly
    # (duplicates overflowed a 240 MiB boot partition).
    if [ -f "$_mnt/boot/vmlinuz-$_kver" ]; then
        _ext_linux="/vmlinuz-$_kver"
    elif [ -f "$_mnt/boot/vmlinux-$_kver" ]; then
        _ext_linux="/vmlinux-$_kver"
    else
        die "no kernel image for $_kver under /boot"
    fi
    _ext_initrd="/initrd.img-$_kver"
    sudo mkdir -p "$_mnt/boot/extlinux"
    sudo sh -c "cat > '$_mnt/boot/extlinux/extlinux.conf'" <<EXTLINUX
menu title Vitruvian Boot
timeout 3
default vitruvian

label vitruvian
    menu label Vitruvian
    linux $_ext_linux
    initrd $_ext_initrd
    fdtdir /dtbs/
$_fdt_line
    append root=$_ext_rootdev rootfstype=EXTROOTFS rw rootwait console=$_ext_console $_append_tail
EXTLINUX
    sudo sed -i "s/EXTROOTFS/$_root_fs/" "$_mnt/boot/extlinux/extlinux.conf"

    # Hardkernel's U-Boot has no extlinux support and loads boot.ini; write
    # one with the same cmdline. The other boards' U-Boots read extlinux.
    if [ "$_board" = "amlogic" ]; then
        _dtb_bootini="${_boot_dtb}"
        [ -n "$_dtb_bootini" ] || {
            for _dtb in $_dtb_files; do
                _dtb_bootini="$_dtb"
                break
            done
        }
        _dtb_bootini="${_dtb_bootini:-amlogic/meson-g12b-odroid-n2.dtb}"
        sudo sh -c "cat > '$_mnt/boot/boot.ini'" <<BBOOTINI
echo 'V\OS U-Boot boot.ini ($_board)'
setenv bootargs root=$_ext_rootdev rootfstype=$_root_fs rw rootwait console=$_ext_console $_append_tail
for dev in 0 1; do
  if load mmc \${dev}:1 \${kernel_addr_r} $_ext_linux; then
    if load mmc \${dev}:1 \${ramdisk_addr_r} $_ext_initrd; then
      if load mmc \${dev}:1 \${fdt_addr_r} /dtbs/$_dtb_bootini; then
        booti \${kernel_addr_r} \${ramdisk_addr_r} \${fdt_addr_r}
      fi
    fi
  fi
done
BBOOTINI
        log_info "  wrote /boot/boot.ini (Hardkernel boot_scripts path) dtb=$_dtb_bootini console=$_ext_console"
    fi

    # Kernel/initrd stay under versioned names only; see _ext_linux.

    case "$_root_fs" in
        # passno 0: fsck.xfs is a no-op; do not schedule a fake check.
        xfs)  _root_mkfs="xfs";   _root_pass=0 ;;
        ext4) _root_mkfs="ext4";  _root_pass=1 ;;
    esac
    sudo sh -c "cat > '$_mnt/etc/fstab'" <<FSTAB
$_ext_rootdev  /        $_root_mkfs  defaults,noatime  0 $_root_pass
$_ext_bootdev  /boot    vfat         defaults          0 2
FSTAB

    # Stage U-Boot from the rootfs (/usr/lib/u-boot/<variant>/) before unmount. U-Boot is per-board;
    # VOS_UBOOT_VARIANT overrides the table default.
    _uboot_stage=""
    # uboot_variant may list several dirs, staged in order (k3: R5 and A53).
    _variants="${VOS_UBOOT_VARIANT:-$(board_config "$_board" uboot_variant)}"
    _uboot_fat="$(board_config "$_board" uboot_fat_files 2>/dev/null)"
    if [ -n "$_variants" ]; then
        _found_any=0
        for _variant in $_variants; do
            if [ -d "$_mnt/usr/lib/u-boot/$_variant" ]; then
                [ -n "$_uboot_stage" ] || _uboot_stage="$(mktemp -d)"
                sudo cp -a "$_mnt/usr/lib/u-boot/$_variant/." "$_uboot_stage/"
                log_info "Staged U-Boot variant '$_variant' from the rootfs"
                _found_any=1
            fi
        done
        if [ "$_found_any" != 1 ] && [ -d "$_mnt/usr/lib/u-boot" ]; then
            log_warn "U-Boot variants '${_variants}' not found in the rootfs."
            log_warn "Available: $(ls "$_mnt/usr/lib/u-boot" 2>/dev/null | tr '\n' ' ')"
            log_warn "Set VOS_UBOOT_VARIANT to one of these, or fix uboot_variant in boards.sh."
        fi
    fi

    # FS-mode boot ROMs (AM62x) load the chain as files from the FAT boot
    # partition; a raw dd there would land in the GPT.
    _fat_chain_ok=0
    if [ "$_uboot_fat" = 1 ]; then
        _fat_src="$_uboot_stage"
        # Hand-placed firmware/<board>/ wins, same as the raw-flash path.
        if [ -d "$_basedir/firmware/$_board" ]; then
            _fat_src="$_basedir/firmware/$_board"
        fi
        if [ -n "$_fat_src" ] && [ -d "$_fat_src" ]; then
            # Contract provenance for these files: hand-placed
            # firmware/<board>/, else the chain staged out of the rootfs.
            _blob_source "$_fat_src"
            for _bf in tiboot3.bin tispl.bin u-boot.img; do
                if [ -f "$_fat_src/$_bf" ]; then
                    sudo cp "$_fat_src/$_bf" "$_mnt/boot/$_bf"
                    log_info "  FAT boot file $_bf copied to boot partition"
                    blob_manifest_record "$_bf" "$_blob_kind" "$_blob_src" \
                        "unverified" ""
                else
                    log_warn "  FAT boot file $_bf not in $_fat_src"
                fi
            done
        fi
        # Debian does not ship tiboot3.bin/tispl.bin; refuse to publish a
        # boot partition the BootROM cannot use.
        if [ -f "$_mnt/boot/tiboot3.bin" ]; then
            _fat_chain_ok=1
        else
            die "$_board uboot_fat_files: no tiboot3.bin on the boot partition (Debian u-boot-sitara-binaries ships u-boot-spl.bin/u-boot.img only; place a real k3 chain in firmware/$_board/ or build it with TI k3-image-gen)"
        fi
    fi

    _mark_installed_root "$_mnt" "$_root_fs"
    _seal_machine_identity "$_mnt"
    qemu_eject "$_mnt" "$_board_arch"

    sudo umount -l "$_mnt/dev"  2>/dev/null || true
    sudo umount -l "$_mnt/proc" 2>/dev/null || true
    sudo umount -l "$_mnt/sys"  2>/dev/null || true
    sudo umount -l "$_mnt/boot" 2>/dev/null || true
    sudo umount -l "$_mnt"      2>/dev/null || true

    if ! flash_bootloader; then
        [ -n "$_uboot_stage" ] && sudo rm -rf "$_uboot_stage"
        _loop_image_cleanup
        trap - EXIT INT TERM
        return 1
    fi

    [ -n "$_uboot_stage" ] && sudo rm -rf "$_uboot_stage"

    _loop_image_cleanup
    trap - EXIT INT TERM

    log_info "$_label image created: $_raw"
    log_info "Write to SD card: dd if=$_raw of=/dev/sdX bs=4M status=progress"
}
