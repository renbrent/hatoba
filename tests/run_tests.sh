#!/bin/bash
# Hatoba test runner
# Usage: ./tests/run_tests.sh [test_name]
# Runs all .htb files in tests/ or a single named test.

HATOBA=./hatoba
PASS=0
FAIL=0
ERRORS=""

run_one() {
    local src="$1"
    local base="${src%.htb}"
    local name="$(basename "$base")"
    local expected="${base}.expected"
    local asm_file="/tmp/hatoba_test_${name}.asm"
    local obj_file="/tmp/hatoba_test_${name}.o"
    local bin_file="/tmp/hatoba_test_${name}"

    if [ ! -f "$expected" ]; then
        echo "  SKIP  $name (no .expected file)"
        return
    fi

    # Compile .htb -> .asm
    if ! $HATOBA "$src" -o "$asm_file" >/dev/null 2>&1; then
        echo "  FAIL  $name (compilation failed)"
        FAIL=$((FAIL + 1))
        ERRORS="$ERRORS\n  $name: compilation failed"
        rm -f "$asm_file"
        return
    fi

    # Assemble
    if ! nasm -f elf64 "$asm_file" -o "$obj_file" 2>/dev/null; then
        echo "  FAIL  $name (assembly failed)"
        FAIL=$((FAIL + 1))
        ERRORS="$ERRORS\n  $name: nasm failed"
        rm -f "$asm_file" "$obj_file"
        return
    fi

    # Link
    if ! gcc -no-pie "$obj_file" -o "$bin_file" 2>/dev/null; then
        echo "  FAIL  $name (link failed)"
        FAIL=$((FAIL + 1))
        ERRORS="$ERRORS\n  $name: link failed"
        rm -f "$asm_file" "$obj_file" "$bin_file"
        return
    fi

    # Run and compare
    actual=$("$bin_file" 2>&1)
    expected_out=$(cat "$expected")

    if [ "$actual" = "$expected_out" ]; then
        echo "  PASS  $name"
        PASS=$((PASS + 1))
    else
        echo "  FAIL  $name (output mismatch)"
        echo "    expected: $(echo "$expected_out" | head -3)"
        echo "    actual:   $(echo "$actual" | head -3)"
        FAIL=$((FAIL + 1))
        ERRORS="$ERRORS\n  $name: output mismatch"
    fi

    rm -f "$asm_file" "$obj_file" "$bin_file"
}

echo "Running Hatoba tests..."
echo ""

if [ -n "$1" ]; then
    run_one "tests/$1.htb"
else
    for src in tests/*.htb; do
        run_one "$src"
    done
fi

echo ""
echo "Results: $PASS passed, $FAIL failed"
if [ $FAIL -gt 0 ]; then
    echo -e "Failures:$ERRORS"
    exit 1
fi
