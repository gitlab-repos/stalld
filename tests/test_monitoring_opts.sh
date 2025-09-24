#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Test script for stalld monitoring function
# monitoring options:
#           -a/--affinity: limit stalld's affinity

SCRIPT_DIR=$(dirname "${BASH_SOURCE[0]}")
source "$SCRIPT_DIR/utils.sh"

TEST_RESULTS=()

verify_cpu_affinity() {
    local pid=$1 expected=$2
    local current=$(grep "^Cpus_allowed_list:" "/proc/$pid/status" | cut -d: -f2 | tr -d ' \t')
    log_info "Current affinity: $current"
    [ -z "$current" ] && return 1
    
    case "$expected" in
        *,*) [[ "$current" == "$expected" ]] ;;
        *-*) [[ "$current" == "$expected" ]] || [[ "$current" == "${expected/-/,}" ]] ;;
        *) [[ "$current" == "$expected" ]] || [[ "$current" == "$expected-$expected" ]] ;;
    esac
}

run_test() {
    local affinity=$1 test_name=$2
    log_info "Testing $test_name: CPUs $affinity"
    
    start_stalld "-v -l -a $affinity" /dev/null
    
    local result=0
    if ! [[ -d "/proc/$STALLD_PID" ]]; then
        log_error "stalld process died unexpectedly"
        TEST_RESULTS+=("$test_name:FAIL")
    elif verify_cpu_affinity "$STALLD_PID" "$affinity"; then
        log_success "$test_name test passed: CPUs $affinity"
        TEST_RESULTS+=("$test_name:PASS")
    else
        log_error "$test_name test failed"
        TEST_RESULTS+=("$test_name:FAIL")
    fi
    
    stop_stalld
}

test_single_cpu() {
    local cpu_count=$1
    local testname="Single CPU Affinity"
    log_info "=== Test 1: $testname ==="
    local target_cpu=$([ "$cpu_count" -ge 2 ] && echo "1" || echo "0")
    run_test "$target_cpu" $testname
}

test_continuous_cpu() {
    local cpu_count=$1
    local testname="Continuous CPU Affinity"
    log_info "=== Test 2: $testname ==="
    
    if [ "$cpu_count" -ge 4 ]; then
        run_test "0-2" $testname
    elif [ "$cpu_count" -ge 2 ]; then
        run_test "0-1" $testname
    else
        log_info "Skipping $testname test (need at least 2 CPUs)"
        TEST_RESULTS+=("$testname:SKIP")
    fi
}

test_discontinuous_cpu() {
    local testname="Discontinuous CPU Affinity"
    local cpu_count=$1
    log_info "=== Test 3: $testname ==="
    
    if [ "$cpu_count" -ge 4 ]; then
        run_test "0,2" $testname
    else
        log_info "Skipping $testname test (need at least 4 CPUs)"
        TEST_RESULTS+=("$testname:SKIP")
    fi
}

main() {
    local cpu_count=$(nproc)
    local testsuite_name="Monitoring Options"

    log_header "stalld $testsuite_name Test Suite"
    log_subheader "Test Suite: $testsuite_name"
    echo
    
    check_prerequisites
    echo
    
    log_info "System has $cpu_count CPUs"
    
    test_single_cpu "$cpu_count"
    echo
    test_continuous_cpu "$cpu_count"
    echo
    test_discontinuous_cpu "$cpu_count"
    
    echo
    # Print test summary and determine exit code
    print_test_summary "${TEST_RESULTS[@]}"
    local failed=$?
    if [ "$failed" -eq 0 ]; then
        log_success "[SUITE RESULT] $testsuite_name Test Suite: PASSED"
        exit 0
    else
        log_error "[SUITE RESULT] $testsuite_name Test Suite: FAILED"
        exit 1
    fi
}

main "$@"