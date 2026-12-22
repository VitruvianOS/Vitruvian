#!/bin/bash
#
# Copyright 2026, Dario Casalinuovo. All rights reserved.
# Distributed under the terms of the MIT License.
#
# nvidia_lane.sh: host tests for the NVIDIA opt-in lane (decide tool, enable
# helper, dkms hook). Runs against a scratch tree with stubbed commands; no
# apt, no dkms, no /etc writes. VM or hardware runtime stays UNKNOWN here.
#
# Usage: src/tests/vos/nvidia_lane.sh
# Exit: 0 all checks green, 1 at least one FAIL, 2 setup error.

set -u

REPO="$(cd "$(dirname "$0")/../../.." && pwd)"
DECIDE="$REPO/build/scripts/lib/nvidia-decide.sh"
ENABLE="$REPO/data/libexec/vos-nvidia-enable"
HOOK="$REPO/data/libexec/vos-nvidia-dkms-hook"

for _f in "$DECIDE" "$ENABLE" "$HOOK"; do
	[ -f "$_f" ] || { echo "missing $_f" >&2; exit 2; }
done

pass=0
fail=0

ok() {
	pass=$((pass + 1))
	printf 'ok   %s\n' "$1"
}

failed() {
	fail=$((fail + 1))
	printf 'FAIL %s\n' "$1"
}

SCRATCH="$REPO/.nvidia-lane-test.$$"
mkdir -p "$SCRATCH" || exit 2
trap 'rm -rf "$SCRATCH"' EXIT INT TERM

# --- decide tool ------------------------------------------------------

if sh "$DECIDE" selftest > "$SCRATCH/selftest.out" 2>&1; then
	ok "decide selftest ($(tail -1 "$SCRATCH/selftest.out"))"
else
	failed "decide selftest"
	cat "$SCRATCH/selftest.out"
fi

PLAN="$(sh "$DECIDE" print-plan)"
_dl="$(printf '%s\n' "$PLAN" | grep -n 'modprobe.d/nvidia.conf' | head -1 | cut -d: -f1)"
_al="$(printf '%s\n' "$PLAN" | grep -n '^apt-get' | head -1 | cut -d: -f1)"
_kl="$(printf '%s\n' "$PLAN" | grep -n '^IGNORE_PREEMPT_RT_PRESENCE=1 dkms' | head -1 | cut -d: -f1)"
if [ -n "$_dl" ] && [ -n "$_al" ] && [ -n "$_kl" ] \
	&& [ "$_dl" -gt "$_al" ] && [ "$_dl" -gt "$_kl" ]; then
	ok "print-plan lands the KMS drop after the install and the dkms build"
else
	failed "print-plan KMS drop order (drop=$_dl apt=$_al dkms=$_kl)"
fi

if printf '%s\n' "$PLAN" | grep -q 'add --accept-rt' \
	&& printf '%s\n' "$PLAN" | grep -q 'NVIDIA does not support RT'; then
	ok "print-plan carries the PREEMPT_RT refusal warning"
else
	failed "print-plan PREEMPT_RT warning"
fi

if printf '%s\n' "$PLAN" | grep -q 'DPkg::Post-Invoke'; then
	ok "print-plan carries the package-upgrade rebuild step"
else
	failed "print-plan DPkg::Post-Invoke step"
fi

# --- enable harness ---------------------------------------------------

new_harness() {
	H="$SCRATCH/$1"
	mkdir -p "$H/bin" "$H/etc" "$H/state"
	# The enable helper checks the uid; the harness runs it anywhere, so
	# stub id to always answer 0 (item: passes only as root otherwise).
	cat > "$H/bin/id" <<EOF
#!/bin/sh
if [ "\${1:-}" = "-u" ]; then
	printf '0\n'
	exit 0
fi
exec /usr/bin/id "\$@"
EOF
	cat > "$H/bin/apt-get" <<EOF
#!/bin/sh
printf 'apt-get %s\n' "\$*" >> "$H/calls"
if [ -f "$H/etc/modprobe.d/nvidia.conf" ]; then
	echo drop-before-install >> "$H/order"
fi
exit "\$(cat "$H/apt.rc" 2>/dev/null || echo 0)"
EOF
	cat > "$H/bin/dkms" <<EOF
#!/bin/sh
printf 'dkms %s\n' "\$*" >> "$H/calls"
env | grep '^IGNORE_PREEMPT_RT_PRESENCE=' >> "$H/calls"
case "\${1:-}" in
status)
	# answer the enable helper's installed check; a harness can flip
	# "$H/dkms.skip" to make status report a skipped build.
	if [ -f "$H/dkms.skip" ]; then
		printf 'nvidia/570.124.06, %s, x86_64: added\n' "\${3:-kernel}"
	else
		printf 'nvidia/570.124.06, %s, x86_64: installed\n' "\${3:-kernel}"
	fi
	;;
esac
exit 0
EOF
	for _c in update-initramfs update-grub; do
		cat > "$H/bin/$_c" <<EOF
#!/bin/sh
printf '$_c %s\n' "\$*" >> "$H/calls"
exit 0
EOF
	done
	chmod +x "$H/bin/"*
}

run_enable() {
	_h="$1"; _gpu="$2"; _rt="$3"; shift 3
	env NVIDIA_DECIDE_ARCH=amd64 NVIDIA_DECIDE_GPU="$_gpu" \
		NVIDIA_DECIDE_STATE_DIR="$_h/state" \
		VOS_NVIDIA_DECIDE="$DECIDE" \
		VOS_NVIDIA_ENABLE_ETC="$_h/etc" \
		VOS_NVIDIA_HOOK_SRC="$HOOK" \
		VOS_NVIDIA_ENABLE_PATH="$_h/bin" \
		VOS_NVIDIA_ENABLE_RT="$_rt" \
		sh "$ENABLE" "$@"
}

# success on a non-RT kernel: everything lands, in order
new_harness ok
run_enable "$H" 10de:2204 0 > "$H/out" 2> "$H/err"
rc=$?
if [ "$rc" -eq 0 ]; then
	ok "enable succeeds on an eligible non-RT box"
else
	failed "enable success (rc=$rc): $(cat "$H/err")"
fi
if [ -f "$H/order" ]; then
	failed "enable wrote the KMS drop before the install finished"
else
	ok "enable writes no KMS drop until the install and dkms succeed"
fi
_apt_l="$(grep -n '^apt-get' "$H/calls" | head -1 | cut -d: -f1)"
_dkms_l="$(grep -n '^dkms' "$H/calls" | head -1 | cut -d: -f1)"
if [ -n "$_apt_l" ] && [ -n "$_dkms_l" ] && [ "$_apt_l" -lt "$_dkms_l" ]; then
	ok "enable runs apt-get before the dkms build"
else
	failed "enable call order (apt=$_apt_l dkms=$_dkms_l)"
fi
if grep -q '^options nvidia-drm modeset=1$' "$H/etc/modprobe.d/nvidia.conf" 2>/dev/null \
	&& grep -q '^blacklist nouveau$' "$H/etc/modprobe.d/nvidia.conf" 2>/dev/null; then
	ok "KMS drop carries modeset=1 and the nouveau blacklist"
else
	failed "KMS drop content"
fi
_staging="$(find "$H/etc/modprobe.d" -name '.nvidia.conf.*' 2>/dev/null)"
if [ -z "$_staging" ]; then
	ok "KMS drop landed by rename, no staging file left behind"
else
	failed "KMS drop staging left behind: $_staging"
fi
_conf="$H/etc/apt/apt.conf.d/90vos-nvidia-dkms"
if grep -q '^DPkg::Post-Invoke { ".*vos-nvidia-dkms-hook"; };$' "$_conf" 2>/dev/null; then
	ok "apt Post-Invoke rebuild conf written (all kernels, failures visible)"
else
	failed "apt Post-Invoke rebuild conf"
fi
if [ -x "$H/etc/kernel/postinst.d/vos-nvidia-dkms" ]; then
	ok "kernel postinst hook installed"
else
	failed "kernel postinst hook installed"
fi
if grep -q '^VOS_NVIDIA_PROPRIETARY=1$' "$H/etc/vos/nvidia.conf" 2>/dev/null; then
	ok "lane marker written last"
else
	failed "lane marker"
fi
if grep -q '^decision=nvidia-proprietary$' "$H/state/scheduler.conf" 2>/dev/null; then
	ok "decide recorded the machine"
else
	failed "decide machine record"
fi

# failed install: nothing may be left behind
new_harness aptfail
echo 1 > "$H/apt.rc"
run_enable "$H" 10de:2204 0 > "$H/out" 2> "$H/err"
rc=$?
if [ "$rc" -ne 0 ]; then
	ok "enable fails when apt-get fails (rc=$rc)"
else
	failed "enable ignored a failed apt-get"
fi
if [ -f "$H/etc/modprobe.d/nvidia.conf" ] || [ -f "$H/etc/vos/nvidia.conf" ] \
	|| [ -f "$H/etc/apt/apt.conf.d/90vos-nvidia-dkms" ]; then
	failed "failed install left files behind"
else
	ok "failed install leaves no KMS drop, marker or apt conf"
fi

# dkms exits 0 but skips the kernel: the KMS drop must not land
new_harness dkmskip
touch "$H/dkms.skip"
run_enable "$H" 10de:2204 0 > "$H/out" 2> "$H/err"
rc=$?
if [ "$rc" -ne 0 ] && grep -q 'dkms did not install' "$H/err"; then
	ok "enable refuses the KMS drop when dkms skipped the kernel"
else
	failed "dkms skip handling (rc=$rc): $(cat "$H/err")"
fi
if [ -f "$H/etc/modprobe.d/nvidia.conf" ] || [ -f "$H/etc/vos/nvidia.conf" ] \
	|| [ -f "$H/etc/apt/apt.conf.d/90vos-nvidia-dkms" ]; then
	failed "dkms skip left files behind"
else
	ok "dkms skip leaves no KMS drop, marker or apt conf"
fi

# a stale drop from a previous enable must be removed when this run's
# dkms install fails, so nouveau is not left blacklisted without the
# module
new_harness stale
mkdir -p "$H/etc/modprobe.d"
printf 'options nvidia-drm modeset=1\nblacklist nouveau\n' \
	> "$H/etc/modprobe.d/nvidia.conf"
touch "$H/dkms.skip"
run_enable "$H" 10de:2204 0 > "$H/out" 2> "$H/err"
rc=$?
if [ "$rc" -ne 0 ] && [ ! -f "$H/etc/modprobe.d/nvidia.conf" ] \
	&& grep -q 'removed any stale KMS drop' "$H/err"; then
	ok "enable removes a stale KMS drop when dkms fails"
else
	failed "stale drop removal (rc=$rc): $(cat "$H/err")"
fi

# PREEMPT_RT: refuse without --accept-rt, proceed with it
new_harness rtrefuse
run_enable "$H" 10de:2204 1 > "$H/out" 2> "$H/err"
rc=$?
if [ "$rc" -ne 0 ] && grep -q 'PREEMPT_RT' "$H/err" && grep -q -e '--accept-rt' "$H/err"; then
	ok "enable refuses PREEMPT_RT without --accept-rt, says why"
else
	failed "PREEMPT_RT refusal (rc=$rc): $(cat "$H/err")"
fi
if [ -f "$H/etc/modprobe.d/nvidia.conf" ] || [ -d "$H/etc/vos" ]; then
	failed "PREEMPT_RT refusal left files behind"
else
	ok "PREEMPT_RT refusal leaves no files"
fi

new_harness rtaccept
run_enable "$H" 10de:2204 1 --accept-rt > "$H/out" 2> "$H/err"
if [ "$?" -eq 0 ] && [ -f "$H/etc/modprobe.d/nvidia.conf" ]; then
	ok "enable proceeds on PREEMPT_RT with --accept-rt"
else
	failed "PREEMPT_RT --accept-rt"
fi

new_harness rtflag
run_enable "$H" 10de:2204 0 --bogus > "$H/out" 2> "$H/err"
if [ "$?" -ne 0 ] && grep -q 'usage' "$H/err"; then
	ok "enable rejects unknown arguments with usage"
else
	failed "enable unknown argument handling"
fi

# ineligible GPU: refuse before touching anything
new_harness intel
run_enable "$H" 8086:46a6 0 > "$H/out" 2> "$H/err"
if [ "$?" -ne 0 ] && [ ! -f "$H/etc/modprobe.d/nvidia.conf" ]; then
	ok "enable refuses an Intel-only box before writing files"
else
	failed "Intel-only refusal"
fi

# --- dkms hook --------------------------------------------------------

new_hook() {
	HH="$SCRATCH/hook-$1"
	mkdir -p "$HH/etc/vos" "$HH/src/nvidia-current-570.124.06" "$HH/bin" \
		"$HH/modules/6.12.0-rt-amd64" "$HH/modules/6.12.0-amd64"
	cat > "$HH/bin/dkms" <<EOF
#!/bin/sh
printf 'dkms %s\n' "\$*" >> "$HH/calls"
env | grep '^IGNORE_PREEMPT_RT_PRESENCE=' >> "$HH/calls"
exit "\$(cat "$HH/dkms.rc" 2>/dev/null || echo 0)"
EOF
	chmod +x "$HH/bin/dkms"
	printf 'PACKAGE_NAME="nvidia-current"\nBUILD_EXCLUSIVE_CONFIG="PREEMPT_RT"\n' \
		> "$HH/src/nvidia-current-570.124.06/dkms.conf"
}

run_hook() {
	_dir="$1"; shift
	env VOS_NVIDIA_DKMS_ETC="$_dir/etc" VOS_NVIDIA_DKMS_SRC="$_dir/src" \
		VOS_NVIDIA_DKMS_MODULES="$_dir/modules" \
		PATH="$_dir/bin:$PATH" sh "$HOOK" "$@"
}

new_hook inert
run_hook "$HH"
if [ "$?" -eq 0 ] && [ ! -f "$HH/calls" ]; then
	ok "hook is inert without the lane marker"
else
	failed "hook inertness"
fi

new_hook rebuild
printf 'VOS_NVIDIA_PROPRIETARY=1\n' > "$HH/etc/vos/nvidia.conf"
run_hook "$HH" "6.12.0-rt-amd64"
if grep -q '^#BUILD_EXCLUSIVE_CONFIG=' "$HH/src/nvidia-current-570.124.06/dkms.conf" \
	&& grep -q '^dkms autoinstall -k 6.12.0-rt-amd64$' "$HH/calls" \
	&& grep -q '^IGNORE_PREEMPT_RT_PRESENCE=1$' "$HH/calls"; then
	ok "hook neutralises a fresh dkms.conf and rebuilds the RT kernel"
else
	failed "hook rebuild: $(cat "$HH/calls" 2>/dev/null)"
fi

new_hook noarg
printf 'VOS_NVIDIA_PROPRIETARY=1\n' > "$HH/etc/vos/nvidia.conf"
run_hook "$HH"
if [ "$?" -eq 0 ] \
	&& grep -q '^dkms autoinstall -k 6.12.0-rt-amd64$' "$HH/calls" \
	&& grep -q '^dkms autoinstall -k 6.12.0-amd64$' "$HH/calls"; then
	ok "hook without a kernel argument rebuilds every installed kernel"
else
	failed "hook without argument: $(cat "$HH/calls" 2>/dev/null)"
fi

new_hook failrc
printf 'VOS_NVIDIA_PROPRIETARY=1\n' > "$HH/etc/vos/nvidia.conf"
echo 1 > "$HH/dkms.rc"
run_hook "$HH" "6.12.0-rt-amd64" 2> "$HH/err"
if [ "$?" -ne 0 ] && grep -q 'rebuild for 6.12.0-rt-amd64 failed' "$HH/err"; then
	ok "hook reports a failed rebuild and exits non-zero"
else
	failed "hook failure visibility: $(cat "$HH/err" 2>/dev/null)"
fi

# the apt Post-Invoke command, replayed as apt would run it
new_harness postinvoke
run_enable "$H" 10de:2204 0 > "$H/out" 2> "$H/err"
CMD="$(sed -n 's/^DPkg::Post-Invoke { "\(.*\)"; };$/\1/p' \
	"$H/etc/apt/apt.conf.d/90vos-nvidia-dkms")"
CMD="$(printf '%s' "$CMD" | sed \
	"s|/etc/vos/nvidia.conf|$H/etc/vos/nvidia.conf|g;
	s|/usr/libexec/vos-nvidia-dkms-hook|$HOOK|g")"
mkdir -p "$H/src/nvidia-current-570.124.06" "$H/modules/6.12.0-amd64"
printf 'PACKAGE_NAME="nvidia-current"\nBUILD_EXCLUSIVE_CONFIG="PREEMPT_RT"\n' \
	> "$H/src/nvidia-current-570.124.06/dkms.conf"
: > "$H/calls"
env VOS_NVIDIA_DKMS_ETC="$H/etc" VOS_NVIDIA_DKMS_SRC="$H/src" \
	VOS_NVIDIA_DKMS_MODULES="$H/modules" \
	PATH="$H/bin:$PATH" sh -c "$CMD"
if grep -q '^#BUILD_EXCLUSIVE_CONFIG=' "$H/src/nvidia-current-570.124.06/dkms.conf" \
	&& grep -q '^dkms autoinstall -k 6.12.0-amd64$' "$H/calls"; then
	ok "Post-Invoke replay rebuilds every kernel after a package upgrade"
else
	failed "Post-Invoke replay: $(cat "$H/calls" 2>/dev/null)"
fi

# --- summary ----------------------------------------------------------

printf 'nvidia_lane: %s/%s checks green\n' "$pass" "$((pass + fail))"
[ "$fail" -eq 0 ]
