#!/bin/bash
# Hatoba test runner
# Usage: ./tests/run_tests.sh [test_name]
# Runs all .htb files in tests/ or a single named test.
# Tests are run at both -O0 (default) and -O1 (optimized).

HATOBA=./hatoba
PASS=0
FAIL=0
ERRORS=""

run_one() {
    local src="$1"
    local opt_flag="$2"
    local opt_label="$3"
    local base="${src%.htb}"
    local name="$(basename "$base")"
    local expected="${base}.expected"
    local asm_file="/tmp/hatoba_test_${name}${opt_label}.asm"
    local obj_file="/tmp/hatoba_test_${name}${opt_label}.o"
    local bin_file="/tmp/hatoba_test_${name}${opt_label}"

    if [ ! -f "$expected" ]; then
        echo "  SKIP  $name $opt_label (no .expected file)"
        return
    fi

    # Compile .htb -> .asm
    if ! $HATOBA $opt_flag "$src" -o "$asm_file" >/dev/null 2>&1; then
        echo "  FAIL  $name $opt_label (compilation failed)"
        FAIL=$((FAIL + 1))
        ERRORS="$ERRORS\n  $name $opt_label: compilation failed"
        rm -f "$asm_file"
        return
    fi

    # Assemble
    if ! nasm -f elf64 "$asm_file" -o "$obj_file" 2>/dev/null; then
        echo "  FAIL  $name $opt_label (assembly failed)"
        FAIL=$((FAIL + 1))
        ERRORS="$ERRORS\n  $name $opt_label: nasm failed"
        rm -f "$asm_file" "$obj_file"
        return
    fi

    # Link
    if ! gcc -no-pie "$obj_file" -o "$bin_file" 2>/dev/null; then
        echo "  FAIL  $name $opt_label (link failed)"
        FAIL=$((FAIL + 1))
        ERRORS="$ERRORS\n  $name $opt_label: link failed"
        rm -f "$asm_file" "$obj_file" "$bin_file"
        return
    fi

    # Run and compare
    actual=$("$bin_file" 2>&1)
    expected_out=$(cat "$expected")

    if [ "$actual" = "$expected_out" ]; then
        echo "  PASS  $name $opt_label"
        PASS=$((PASS + 1))
    else
        echo "  FAIL  $name $opt_label (output mismatch)"
        echo "    expected: $(echo "$expected_out" | head -3)"
        echo "    actual:   $(echo "$actual" | head -3)"
        FAIL=$((FAIL + 1))
        ERRORS="$ERRORS\n  $name $opt_label: output mismatch"
    fi

    rm -f "$asm_file" "$obj_file" "$bin_file"
}

run_all_opts() {
    local src="$1"
    run_one "$src" "" "-O0"
    run_one "$src" "-O1" "-O1"
}

echo "Running Hatoba tests..."
echo ""

if [ -n "$1" ]; then
    run_all_opts "tests/$1.htb"
else
    for src in tests/*.htb; do
        run_all_opts "$src"
    done
fi

echo ""
echo "Results: $PASS passed, $FAIL failed"
if [ $FAIL -gt 0 ]; then
    echo -e "Failures:$ERRORS"
    exit 1
fi
