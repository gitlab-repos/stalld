#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Test script for stalld logging function
# logging options:
#    -l/--log_only: only log information (do not boost)
#    -v/--verbose: print info to the std output
#    -k/--log_kmsg: print log to the kernel buffer
#    -s/--log_syslog: print log to syslog
#    -f/--foreground: run in foreground [implict when -v]

set -euo pipefail

SCRIPT_DIR=$(dirname "${BASH_SOURCE[0]}")
source "$SCRIPT_DIR/utils.sh"

TEST_RESULTS=()

check_verbose_output() {
    local test_name="Verbose Output"
    log_info "=== Test 1: $test_name ==="
    local stderr_file=$(mktemp)

    start_stalld "-v -l" "$stderr_file"

    if [[ -s "$stderr_file" ]]; then
        local log_count=$(grep -c 'stalld:' "$stderr_file" 2>/dev/null || echo '0')
        if [[ $log_count -gt 0 ]]; then
            log_info "Sample stderr output:"
            head -3 "$stderr_file" | sed 's/^/  /'
            log_info "Found stall log in stderr"
            log_success "$test_name success"
            TEST_RESULTS+=("$test_name:PASS")
        else
            log_error "Can't Found stall log in stderr"
            TEST_RESULTS+=("$test_name:FAIL")
        fi
    else
        log_error "stalld process died unexpectedly"
        TEST_RESULTS+=("$test_name:FAIL")
    fi

    rm -f "$stderr_file"
    stop_stalld
}

check_kmsg_output() {
    local test_name="Kmsg Output"
    log_info "=== Test 2: $test_name ==="
    if [[ ! -r /dev/kmsg ]]; then
        log_skip "skip Cannot read /dev/kmsg (requires root)"
        TEST_RESULTS+=("$test_name:SKIP")
        return
    fi

    start_stalld "-k -l"

    local stalld_kmsg_count=0
    if command -v dmesg >/dev/null 2>&1; then
        stalld_kmsg_count=$(dmesg | tail -50 | grep -c "stalld:" 2>/dev/null || echo '0')
    fi

    if [[ $stalld_kmsg_count -gt 0 ]]; then
        log_info "Sample kernel log output:"
        dmesg | grep "stalld:" | tail -2 | sed 's/^/  /'
        log_info "Found $stalld_kmsg_count stalld messages in kernel log"
        log_success "$test_name success"
        TEST_RESULTS+=("$test_name:PASS")
    else
        log_error "No stalld messages found in kernel log"
        TEST_RESULTS+=("$test_name:FAIL")
    fi

    stop_stalld
}

check_syslog_output() {
    local test_name="Syslog Output"
    log_info "=== Test 3: $test_name ==="
    local syslog_files=("/var/log/messages" "/var/log/syslog")
    local found_syslog_file=""

    for syslog_file in "${syslog_files[@]}"; do
        if [[ -r "$syslog_file" ]]; then
            found_syslog_file="$syslog_file"
            break
        fi
    done

    if [[ -z "$found_syslog_file" ]]; then
        log_error "skip No readable syslog file found"
        TEST_RESULTS+=("$test_name:FAIL")
    fi

    local before_lines=$(wc -l <"$found_syslog_file" 2>/dev/null || echo '0')

    start_stalld "-s -l"

    local after_lines=$(wc -l <"$found_syslog_file" 2>/dev/null || echo '0')
    local new_lines=$((after_lines - before_lines))

    if [[ $new_lines -gt 0 ]]; then
        local stalld_syslog_count=$(tail -n "$new_lines" "$found_syslog_file" | grep -c "stalld" 2>/dev/null || echo '0')
        
        if [[ $stalld_syslog_count -gt 0 ]]; then
            log_info "Sample syslog output:"
            tail -n "$new_lines" "$found_syslog_file" | grep "stalld" | head -2 | sed 's/^/  /'
            log_info "Found $stalld_syslog_count stalld messages in $found_syslog_file"
            log_success "$test_name success"
            TEST_RESULTS+=("$test_name:PASS")
        else
            log_error "No stalld messages found in $found_syslog_file"
            TEST_RESULTS+=("$test_name:FAIL")
        fi
    else
        log_error "No stalld messages found in $found_syslog_file"
        TEST_RESULTS+=("$test_name:FAIL")
    fi

    stop_stalld
}

check_foreground_mode() {
    local test_name="Foreground Mode"
    log_info "=== Test 4: $test_name ==="

    start_stalld "-f -l"
    if [[ $! == "$STALLD_PID" ]] ; then
        log_success "$test_name success"
        TEST_RESULTS+=("$test_name:PASS")
    else
        log_error "$test_name failed"
        TEST_RESULTS+=("$test_name:FAIL")
    fi
    stop_stalld
}

check_log_only_mode() {
    local test_name="Log Only Mode"
    log_info "=== Test 5: $test_name ==="
    start_stalld "-l"
    # TODO: how check it right?
    if [[ -n "$STALLD_PID" ]] ; then
        log_success "$test_name success"
        TEST_RESULTS+=("$test_name:PASS")
    else
        log_error "$test_name failed"
        TEST_RESULTS+=("$test_name:FAIL")
    fi
    stop_stalld
}
 
main() {
    local testsuite_name="Logging Options"
    log_header "stalld $testsuite_name Test Suite"
    log_subheader "Test Suite: $testsuite_name"
    echo

    check_prerequisites
    echo

    check_verbose_output
    echo

    check_kmsg_output
    echo

    check_syslog_output
    echo
    
    check_foreground_mode
    echo

    check_log_only_mode
    echo

    print_test_summary "${TEST_RESULTS[@]}"
    local failed=$?

    if [[ $failed -gt 0 ]]; then
        log_error "[SUITE RESULT] $testsuite_name Test Suite: FAILED"
        exit 1
    else
        log_success "[SUITE RESULT] $testsuite_name Test Suite: PASSED"
        exit 0
    fi
}

main "$@"