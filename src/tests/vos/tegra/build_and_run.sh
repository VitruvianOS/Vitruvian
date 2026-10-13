#!/bin/sh
# Build and run the host tests for the Tegra renderer job. Everything
# here is pure logic on fake hardware states: no EGL, no devices, no
# L4T libraries, nothing but the scoring functions.
set -e

cd "$(dirname "$0")/../../../.."

CXX="${CXX:-c++}"
CXXFLAGS="-std=gnu++17 -O1 -g \
	-include headers/build/LinuxBuildCompatibility.h \
	-I headers -I headers/os -I headers/os/support -I headers/private \
	-I headers/private/opengl"

OUT="${OUT:-src/tests/vos/tegra/out}"
mkdir -p "$OUT"

echo "== building renderer_select_test =="
$CXX $CXXFLAGS \
	src/tests/vos/tegra/renderer_select_test.cpp \
	-o "$OUT/renderer_select_test"
echo "== running renderer_select_test =="
"$OUT/renderer_select_test"

echo "ALL TEGRA HOST TEST SCRIPTS DONE"
