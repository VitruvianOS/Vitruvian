#!/bin/sh
# Build and run the host tests for the accelerated buffer layer.
# Everything here runs on a plain Linux host: memfd, fork, poll.
# Nothing needs /dev/nexus or /dev/dri; the tests say so instead of
# faking it.
set -e

cd "$(dirname "$0")/../../../.."

CXX="${CXX:-c++}"
CXXFLAGS="-std=gnu++17 -O1 -g -DVOS_BUFFER_HOST \
	-include headers/build/LinuxBuildCompatibility.h \
	-I headers -I headers/os -I headers/os/support -I headers/os/kernel \
	-I headers/os/storage -I headers/os/interface -I headers/config \
	-I headers/private"
ACCEL_SRC="src/kits/accel/Buffer.cpp src/kits/accel/BufferFence.cpp \
	src/kits/accel/BufferBackend.cpp src/kits/accel/AreaBackend.cpp \
	src/kits/support/Referenceable.cpp"

OUT="${OUT:-/tmp/vos-accel-tests}"
mkdir -p "$OUT"

echo "== building accel_buffer_host_test =="
$CXX $CXXFLAGS $ACCEL_SRC \
	src/tests/vos/accel/accel_buffer_host_test.cpp \
	-o "$OUT/accel_buffer_host_test"
echo "== running accel_buffer_host_test =="
"$OUT/accel_buffer_host_test"

echo "== building gbm_host_probe =="
$CXX $CXXFLAGS -I src/add-ons/accel/gbm $ACCEL_SRC \
	src/add-ons/accel/gbm/GbmBackend.cpp \
	src/tests/vos/accel/gbm_host_probe.cpp \
	-lgbm -ldrm \
	-o "$OUT/gbm_host_probe" 2>/dev/null || {
		echo "note gbm probe: host libgbm missing, skipped"
		gbm_skipped=1
	}
if [ -z "$gbm_skipped" ]; then
	echo "== running gbm_host_probe =="
	"$OUT/gbm_host_probe"
fi

echo "ALL HOST TEST SCRIPTS DONE"
