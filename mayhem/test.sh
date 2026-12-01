#!/usr/bin/env bash
#
# mayhem/test.sh — RUN this repo's OWN functional test suite (already built by mayhem/build.sh).
# exit 0 = pass. EDIT per repo. PATCH-grade oracle: after an agent patches the source, the grader
# rebuilds (build.sh) then runs this. DELETE this file if the repo has no meaningful tests.
#
# IMPORTANT:
#  * Must assert BEHAVIOR/OUTPUT, not just exit status. The oracle has to check asserted values /
#    golden-output diffs / known-answer results — so a PATCH that "fixes" a bug by making the program
#    exit(0) (or any no-op) FAILS here. Running inputs and checking only "exit 0 / didn't crash" is
#    NOT a functional test (it's trivially reward-hackable) — use the project's real assertion suite.
#  * Do NOT build here — mayhem/build.sh already compiled the test suite (with the project's normal
#    flags). This script only RUNS the pre-built tests and reports counts. If the test runner is
#    missing, that's a build.sh bug — fail loudly rather than silently rebuilding.
#  * REQUIRED OUTPUT — a CTRF (https://ctrf.io) summary so Mayhem/the PATCH grader reads the counts:
#      - writes a CTRF JSON report to ${CTRF_REPORT:-$SRC/ctrf-report.json}, and
#      - prints a one-line `CTRF {...}` marker to stdout (same JSON, compact).
#    Only `results.summary` (with tests/passed/failed/pending/skipped/other) is required.
#    Use the emit_ctrf helper below; it computes tests = passed+failed+skipped and sets the exit
#    code (0 iff failed==0). Map your framework's output to passed/failed/skipped.
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${MAYHEM_JOBS:=$(nproc)}"   # build parallelism; env-overridable, falls back to nproc (use -j"$MAYHEM_JOBS")
cd "$SRC"

# emit_ctrf <tool> <passed> <failed> [skipped] [pending] [other]
# Writes a CTRF report (file + stdout `CTRF {...}` marker) and returns non-zero iff failed>0.
emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

# The self-test (mayhem/harnesses/selftest.cpp, built by build.sh with normal flags) prints one
# "PASS <name>" / "FAIL <name>: why" line per known-answer test: GDeflate round trips and header
# checks, zstd frame-size answers on committed .zst fixtures, and the CI manifest parser/matcher on
# upstream's sample manifests. Then the zstd educational decoder must reproduce each fixture's
# original bytes exactly. A test whose line is missing counts as failed.
B="$SRC/mayhem/build/test"
TD="$SRC/mayhem/testdata"
EXPECTED_SELFTEST=37
[ -x "$B/selftest" ] && [ -x "$B/zstd_educational" ] || { echo "test.sh: build.sh did not produce $B/selftest / zstd_educational" >&2; emit_ctrf selftest 0 1; exit 1; }

out=$("$B/selftest" "$SRC/zstd/zstdgpu_ci_tests" "$TD" 2>&1); echo "$out"
passed=$(grep -c '^PASS ' <<<"$out" || true)
failed=$(grep -c '^FAIL ' <<<"$out" || true)
missing=$(( EXPECTED_SELFTEST - passed - failed ))
[ "$missing" -gt 0 ] && { echo "test.sh: $missing self-test result(s) missing"; failed=$(( failed + missing )); }

tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
for z in text rle nums5; do  # single-frame fixtures (the decoder decodes one frame)
  ref="$TD/$z.txt"; [ "$z" = nums5 ] && ref="$TD/nums.txt"
  if "$B/zstd_educational" "$TD/$z.zst" "$tmp/$z.out" >/dev/null && cmp -s "$tmp/$z.out" "$ref"; then
    echo "PASS zstd_educational_$z"; passed=$((passed + 1))
  else
    echo "FAIL zstd_educational_$z: output differs from $ref"; failed=$((failed + 1))
  fi
done
emit_ctrf selftest "$passed" "$failed" 0
