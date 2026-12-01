#!/usr/bin/env bash
#
# mayhem/build.sh — build the DirectStorage fuzz targets and the functional self-test.
#
# Upstream's portable code is the GDeflate codec (GDeflate/GDeflate, on NVIDIA's libdeflate
# fork, a git submodule) and the zstdgpu CPU-side helpers under zstd/. Upstream builds them
# with CMake/MSBuild for Windows (GDeflate's CMakeLists links runtimeobject.lib
# unconditionally), so this compiles the same source lists (GDeflate/3rdparty/libdeflate.cmake,
# GDeflate/GDeflate/CMakeLists.txt) directly.
#
# The libdeflate submodule is not in the tree: the Dockerfile fetches it at the pinned
# submodule commit into $LIBDEFLATE_SRC (read-only). It is part of the fuzzed code
# (gdeflate_decompress.c), so it is compiled here with the fuzz flags, out of tree in
# mayhem/build/ (gitignored).
set -euo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
: "${SRC:=/mayhem}"
: "${LIBDEFLATE_SRC:=/opt/toolchains/deps/libdeflate-8ba9502/src}"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"
[ -f "$LIBDEFLATE_SRC/libdeflate.h" ] || { echo "libdeflate source missing at $LIBDEFLATE_SRC" >&2; exit 1; }

B="$SRC/mayhem/build"
H="$SRC/mayhem/harnesses"
GD="$SRC/GDeflate/GDeflate"
CI="$SRC/zstd/zstdgpu_ci_tests"
EDU="$SRC/zstd/ThirdParty/zstd_educational_decoder"
mkdir -p "$B"

ZG="$SRC/zstd/zstdgpu"
# zstdgpu.cpp is one TU: the CPU stream parsers (zstdgpu_CountFramesAndBlocks, _CollectFrames,
# _CollectBlocks, _CountCompressedLiteralsAndSequences) come first, followed by the D3D12 runtime,
# which needs Windows SDK headers and ~33 DXC-generated shader headers that are not in the repo.
# Compile the parsers from upstream's own file: copy it up to the first D3D12-only function,
# dropping the D3D12/DXGI/PIX/shader-blob includes. Regenerated on every build, so an edit
# to zstdgpu.cpp is picked up.
tr -d '\r' < "$ZG/zstdgpu.cpp" | awk '
  /^#if defined\(_GAMING_XBOX_SCARLETT\)/ { skip = 1 }
  skip && /^#include "zstdgpu_assert.h"/   { skip = 0 }
  /^#define D3D12AID_CHECK/                { skip2 = 1 }
  skip2 && /ZstdGpuUpdateDispatchArgs.h/   { skip2 = 0; next }
  /^static uint32_t zstdgpu_Count_SRTs_Stage/ { found = 1; exit }
  !skip && !skip2
  END { if (!found) exit 1 }' > "$B/zstdgpu_cpu.cpp.new"
if cmp -s "$B/zstdgpu_cpu.cpp.new" "$B/zstdgpu_cpu.cpp"; then rm "$B/zstdgpu_cpu.cpp.new"; else mv "$B/zstdgpu_cpu.cpp.new" "$B/zstdgpu_cpu.cpp"; fi
# Asserts: the NONE backend (asserts compiled out); the default TTA backend only prints and
# continues, so either way a malformed stream is caught by ASan/UBSan, not by an assert.
ZG_FLAGS=(-std=c++17 -DZSTDGPU_ASSERT_BACKEND=1 -include "$SRC/mayhem/shims/win_shim.h" -I"$ZG" -I"$SRC/zstd/ThirdParty")

LIBDEFLATE_C="adler32 crc32 deflate_compress deflate_decompress gdeflate_compress gdeflate_decompress
  gzip_compress gzip_decompress utils zlib_compress zlib_decompress x86/cpu_features"

# build_lib <outdir> <cc> <cxx> <flags...>: libdeflate + GDeflate + the zstdgpu CI helpers -> <outdir>/*.a
build_lib() {
  local out="$1" cc="$2" cxx="$3"; shift 3
  local flags=("$@") objs=() ci_objs=() pids=() f o p
  mkdir -p "$out/obj"
  for f in $LIBDEFLATE_C; do
    o="$out/obj/ld_${f//\//_}.o"
    "$cc" "${flags[@]}" -O1 -I"$LIBDEFLATE_SRC" -c "$LIBDEFLATE_SRC/lib/$f.c" -o "$o" & pids+=($!); objs+=("$o")
  done
  for f in GDeflateCompress GDeflateDecompress; do
    o="$out/obj/$f.o"
    "$cxx" "${flags[@]}" -O1 -std=c++17 -I"$LIBDEFLATE_SRC" -I"$GD" -c "$GD/$f.cpp" -o "$o" & pids+=($!); objs+=("$o")
  done
  for f in zstd_frame_size adversarial_manifest; do
    o="$out/obj/$f.o"
    "$cxx" "${flags[@]}" -O1 -std=c++17 -I"$CI" -c "$CI/$f.cpp" -o "$o" & pids+=($!); ci_objs+=("$o")
  done
  "$cxx" "${flags[@]}" -O1 "${ZG_FLAGS[@]}" -c "$B/zstdgpu_cpu.cpp" -o "$out/obj/zstdgpu_cpu.o" & pids+=($!)
  ci_objs+=("$out/obj/zstdgpu_cpu.o")
  "$cc" "${flags[@]}" -O1 -DDISABLE_ZSTDGPU_REFERENCE_STORE -DZDEC_NO_MESSAGE -I"$EDU" \
    -c "$EDU/zstd_decompress.c" -o "$out/obj/zstd_educational.o" & pids+=($!)
  for p in "${pids[@]}"; do wait "$p"; done  # each, so a failed compile fails the build
  rm -f "$out/libgdeflate.a" "$out/libzstdci.a"
  ar rcs "$out/libgdeflate.a" "${objs[@]}"
  ar rcs "$out/libzstdci.a" "${ci_objs[@]}"
}

# 1) The project, instrumented (ASan+UBSan halting, SanCov for libFuzzer, DWARF 3).
FUZZ_FLAGS=($SANITIZER_FLAGS -fsanitize=fuzzer-no-link $DEBUG_FLAGS)
build_lib "$B/fuzz" "$CC" "$CXX" "${FUZZ_FLAGS[@]}"

$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -c "$SRC/mayhem/lsan_off.cc" -o "$B/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$B/standalone_main.o"

# 2) libFuzzer harnesses + their -standalone reproducers.
link_harness() {  # <name> <lib>
  local name="$1" lib="$2"
  $CXX "${FUZZ_FLAGS[@]}" -O1 -std=c++17 -I"$LIBDEFLATE_SRC" -I"$GD" -I"$CI" -I"$ZG" \
    -c "$H/$name.cpp" -o "$B/$name.o"
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE "$B/$name.o" "$B/lsan_off.o" "$lib" \
    -lpthread -o "$SRC/$name"
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS "$B/standalone_main.o" "$B/$name.o" "$B/lsan_off.o" "$lib" \
    -lpthread -o "$SRC/$name-standalone"
}
link_harness fuzz_gdeflate_decompress "$B/fuzz/libgdeflate.a"
link_harness fuzz_gdeflate_roundtrip "$B/fuzz/libgdeflate.a"
link_harness fuzz_zstd_frame_size "$B/fuzz/libzstdci.a"
link_harness fuzz_ci_manifest "$B/fuzz/libzstdci.a"
link_harness fuzz_zstdgpu_frames "$B/fuzz/libzstdci.a"

# 3) The educational zstd decoder exits on malformed input, so it is an AFL file-input target
#    (instrumented with afl-clang-fast; its own reproducer outside afl-fuzz).
mkdir -p "$B/afl"
afl-clang-fast $SANITIZER_FLAGS $DEBUG_FLAGS -O1 -DDISABLE_ZSTDGPU_REFERENCE_STORE -DZDEC_NO_MESSAGE \
  -I"$EDU" -c "$EDU/zstd_decompress.c" -o "$B/afl/zstd_decompress.o"
afl-clang-fast $SANITIZER_FLAGS $DEBUG_FLAGS -O1 -I"$EDU" -c "$H/zstd_educational_main.c" -o "$B/afl/main.o"
afl-clang-fast++ $SANITIZER_FLAGS $DEBUG_FLAGS "$B/afl/main.o" "$B/afl/zstd_decompress.o" "$B/lsan_off.o" \
  -o "$SRC/zstd_educational"

# 4) The functional self-test, with NORMAL flags (no sanitizers), for test.sh.
T="$B/test"
build_lib "$T" "$CC" "$CXX" $COVERAGE_FLAGS
$CXX -O1 $COVERAGE_FLAGS -std=c++17 -I"$LIBDEFLATE_SRC" -I"$GD" -I"$CI" -I"$ZG" "$H/selftest.cpp" \
  "$T/libgdeflate.a" "$T/libzstdci.a" -lpthread -o "$T/selftest"
$CC -O1 $COVERAGE_FLAGS -I"$EDU" "$H/zstd_educational_main.c" "$T/obj/zstd_educational.o" -o "$T/zstd_educational"

echo "build.sh: done"
