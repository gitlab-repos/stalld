#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Test script for stalld backend function
# backend:
#    -b/--backend: backend to be used to search for starving tasks, options are:
#        sched_debug || S: for sched/debug file,
#        queue_track || Q: for tracking enqueue/dequeue of tasks in the runqueues.

SCRIPT_DIR=$(dirname "${BASH_SOURCE[0]}")
source "$SCRIPT_DIR/utils.sh"
TEST_RESULTS=()

check_bpf_prerequisites() {
    if ! check_stalld_binary; then
        return 1
    fi

    [ ! -d "/sys/fs/bpf" ] && { log_info "BPF filesystem not mounted"; return 1; }
    ! command -v bpftool >/dev/null 2>&1 && { log_info "bpftool not found"; return 1; }
    [ "$EUID" -ne 0 ] && { log_info "Root privileges required"; return 1; }
    
    log_info "BPF Prerequisites check passed"
    return 0
}

test_bpf_backend() {
    local test_name="BPF Backend"
    log_info "=== Test 1: $test_name ==="

    if ! check_bpf_prerequisites; then
        log_skip "skipping BPF backend test"
        TEST_RESULTS+=("$test_name:SKIP")
        return 2
    fi

    start_stalld "-l -b queue_track" "/dev/null"

    if sudo bpftool prog list 2>/dev/null | grep -iE "(dequeue_task|sched_switch|enqueue_task)" >/dev/null; then
        log_success "Found stalld BPF program"
        TEST_RESULTS+=("$test_name:PASS")
    else
        log_error "Could not verify BPF program loading"
        TEST_RESULTS+=("$test_name:FAIL")
    fi

    stop_stalld
}

test_debugfs_backend() {
    local test_name="Sched_debug Backend"
    log_info "=== Test 2: $test_name ==="

    local stderr_file=$(mktemp)

    if ! mount | grep -q "debugfs"; then
        log_skip "skipping sched_debug backend test"
        TEST_RESULTS+=("$test_name:SKIP")
        return
    fi

    start_stalld "-v -l -b sched_debug" $stderr_file

    if [[ -s "$stderr_file" ]]; then
        local log_count=$(grep -c 'stalld: /sys/kernel/debug/sched/debug exists' "$stderr_file" 2>/dev/null || echo '0')
        if [[ $log_count -gt 0 ]]; then
            log_success "Found debugfs sched/debug file"
            TEST_RESULTS+=("$test_name:PASS")
        else
            log_error "Can't Found debugfs sched/debug file"
            TEST_RESULTS+=("$test_name:FAIL")
        fi
    else
        log_error "stalld process died unexpectedly"
        TEST_RESULTS+=("$test_name:FAIL")
    fi
    rm "$stderr_file"
    stop_stalld
}

main() {
    local testsuite_name="Backend Options"
    log_header "stalld $testsuite_name Test Suite"
    log_subheader "Test Suite: $testsuite_name"
    echo

    check_prerequisites
    echo

    test_bpf_backend
    echo

    test_debugfs_backend
    echo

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