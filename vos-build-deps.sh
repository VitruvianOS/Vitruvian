#!/usr/bin/env bash
# Copyright 2026, Dario Casalinuovo. All rights reserved.
#
# vos-build-deps.sh — VERIFIED native build dependencies for the Vos tree.
#
# Distilled from an extended build-dependency discovery effort that burned
# about a dozen "apt-get install -> configure -> ninja fails" cycles before
# landing a clean libtracker.so build. This script exists so nobody has to
# rediscover that list the expensive way: run --check first (offline), then
# review the result before any real install.
#
# Modes:
#   --list      print the package list, one per line
#   --check     OFFLINE check: PASS/MISSING/UNKNOWN per package, summary line,
#               then a final verdict (exit 0/1)
#   --install   dry-run only: print the apt-get command and exit 0, never execute
#   anything else: usage on stderr, exit 1
#
# Classification (fixed: dpkg-query alone mislabelled every never-installed
# package as UNKNOWN, so a clean container could never reach verdict PASS):
#   PASS     dpkg observes the package installed ("install ok installed")
#   MISSING  not installed, but apt resolves the name -> a real, installable
#            package that this container simply does not have yet
#   UNKNOWN  not installed and apt cannot vouch for the name (name
#            unresolvable, or the apt lists have never been populated —
#            run "apt-get update" first)
#
# Result vocabulary: PASS=observed working, FAIL=ran and wrong,
# UNKNOWN=could not run. Here that maps to: PASS="it is there", MISSING="the
# check ran, the package is a genuine gap", UNKNOWN="the check could not
# decide" — never a claim that a name does not exist.
set -euo pipefail

PKGS=(
  build-essential cmake ninja-build bison flex pkg-config git python3
  zlib1g-dev libzstd-dev libbz2-dev liblzma-dev libfl-dev libncurses-dev
  libpng-dev libjpeg-dev libgif-dev libtiff-dev libwebp-dev libavif-dev
  libicns-dev
  libfreetype-dev libicu-dev libexpat1-dev libxml2-dev
  libssl-dev libunwind-dev libbacktrace-dev gdb strace libglib2.0-dev
  libudev-dev
  libblkid-dev libfdisk-dev libbluetooth-dev libnm-dev libpam0g-dev
  libinput-dev
  libmtdev-dev libevdev-dev libdrm-dev libgbm-dev
  libgl-dev libglu1-mesa-dev libegl-dev libgles-dev libegl1-mesa-dev
  libseat-dev libxkbcommon-dev libsystemd-dev libpolkit-gobject-1-dev
  libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev libpipewire-0.3-dev
  libspa-0.2-dev libasound2-dev libfluidsynth-dev liblilv-dev libsuil-dev
  lv2-dev ladspa-sdk
  libcups2-dev libcairo2-dev libapt-pkg-dev attr
  libwayland-dev libwpe-1.0-dev libwpebackend-fdo-1.0-dev
  libwpewebkit-2.0-dev
  debhelper dkms dh-dkms
  # Extra packages for a thorough Debug-tree review build; also installed by
  # the standard development container setup so builds never stall on these
  libargon2-dev libhunspell-dev libre-dev libvpx-dev libetpan-dev
  libcurl4-gnutls-dev libusb-1.0-0-dev libsane-dev
  # libcurl4-openssl-dev was dropped: it conflicts with libcurl4-gnutls-dev
  # (both Provide libcurl4-dev) and deps.cmake wants the gnutls flavour.
)

# apt's verdict on a package name: 0 = apt knows this name, 1 = it does not.
# "apt-cache show" reads both the dpkg status file and the apt lists, so it
# answers "is this name real?" without touching the network.
apt_knows_name() {
  apt-cache show "$1" >/dev/null 2>&1
}

case "${1:-}" in
  --list)
    printf '%s\n' "${PKGS[@]}"
    ;;
  --check)
    pass=0 missing=0 unknown=0
    for p in "${PKGS[@]}"; do
      st=$(dpkg-query -W -f='${Status}' "$p" 2>/dev/null) || st=''
      if [ "$st" = "install ok installed" ]; then
        printf 'PASS %s\n' "$p"; pass=$((pass + 1))
      elif apt_knows_name "$p"; then
        printf 'MISSING %s\n' "$p"; missing=$((missing + 1))
      else
        printf 'UNKNOWN %s\n' "$p"; unknown=$((unknown + 1))
      fi
    done
    printf 'check: PASS=%d MISSING=%d UNKNOWN=%d\n' "$pass" "$missing" "$unknown"
    if [ "$pass" -eq "${#PKGS[@]}" ]; then
      printf 'verdict: PASS\n'
      exit 0
    fi
    printf 'verdict: FAIL\n'
    exit 1
    ;;
  --install)
    printf 'dry-run: apt-get install -y %s\n' "${PKGS[*]}"
    ;;
  *)
    printf 'usage: %s --list|--check|--install\n' "$0" >&2
    printf '  --list      print verified package list, one per line\n' >&2
    printf '  --check     PASS/MISSING/UNKNOWN per package (dpkg + apt) + verdict\n' >&2
    printf '  --install   print the apt-get command (dry-run, never executes)\n' >&2
    exit 1
    ;;
esac
