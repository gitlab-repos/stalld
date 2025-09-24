#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Common utilities for stalld test scripts

# Colors for output
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
CYAN='\033[0;36m'
NC='\033[0m' # No Color

# Path to stalld binary
STALLD_BIN="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../stalld"
STALLD_PID=""

# Logging functions
log_info() { 
    echo -e "${YELLOW}[INFO]${NC} $1"
}

log_success() { 
    echo -e "${GREEN}[PASS]${NC} $1"
}

log_error() { 
    echo -e "${RED}[FAIL]${NC} $1"
}

log_skip() {
    echo -e "${CYAN}[SKIP]${NC} $1"
}

log_header() {
    echo -e "${BLUE}=========================================${NC}"
    echo -e "${BLUE}$1${NC}"
    echo -e "${BLUE}=========================================${NC}"
}

log_subheader() {
    echo -e "${CYAN}--- $1 ---${NC}"
}

terminate_process() {
    local pid="$1"
    
    if [[ -n "$pid" ]] && [[ -d "/proc/$pid" ]]; then
        kill -TERM "$pid" 2>/dev/null || true
    fi
}

cleanup() {
    if [[ -f /tmp/stalld.pid ]]; then
        rm -rf /tmp/stalld.pid
    fi
}

trap cleanup EXIT INT TERM

start_stalld() {
    local params="$1"
    local stderr_file="${2:-}"
    params+=" --pidfile /tmp/stalld.pid"

    if [[ -n "$stderr_file" ]]; then
        "$STALLD_BIN" $params 2>"$stderr_file" & 
    else
       "$STALLD_BIN" $params &
    fi
    sleep 3
    STALLD_PID=$(cat /tmp/stalld.pid)
    if [[ -n "$STALLD_PID" ]]; then
        #log_success "Stalld started successfully"
        return 0
    else
        log_error "Failed to start stalld"
        exit 1
    fi
}

stop_stalld() {
    if [[ -n "$STALLD_PID" ]]; then
        terminate_process "$STALLD_PID"
        STALLD_PID=""
    fi
}

# Check if stalld binary exists and is executable
check_stalld_binary() {
    if [[ ! -x "$STALLD_BIN" ]]; then
        log_error "stalld binary not found at $STALLD_BIN"
        log_info "Please build stalld first with 'make'"
        return 1
    fi
    return 0
}

check_prerequisites() {   
    if ! check_stalld_binary; then
        exit 1
    fi
    
    log_info "Prerequisites check passed"
    return 0
}

# Print test summary
print_test_summary() {
    local test_results=("$@")
    local total_tests=${#test_results[@]}
    local passed_tests=0
    local failed_tests=0
    local skipped_tests=0
    
    echo -e "${BLUE}=== Test Summary ===${NC}"
    
    for result in "${test_results[@]}"; do
        local test_name="${result%:*}"
        local test_result="${result#*:}"
        
        case "$test_result" in
            "PASS") passed_tests=$((passed_tests + 1)) ;;
            "FAIL") failed_tests=$((failed_tests + 1)) ;;
            "SKIP") skipped_tests=$((skipped_tests + 1)) ;;
        esac
    done
    
    echo -e "Total tests: $total_tests"
    echo -e "${GREEN}Passed: $passed_tests${NC}"
    echo -e "${RED}Failed: $failed_tests${NC}"
    echo -e "${YELLOW}Skipped: $skipped_tests${NC}"
    echo
    
    return $failed_tests
}

print_result() {
    local test_name="$1"
    local result="$2"
    local details="$3"
    
    if [[ "$result" == "PASS" ]]; then
        echo -e "${GREEN}✓ $test_name: PASS${NC}"
        [[ -n "$details" ]] && echo -e "  ${BLUE}$details${NC}"
    elif [[ "$result" == "SKIP" ]]; then
        echo -e "${YELLOW}○ $test_name: SKIP${NC}"
        [[ -n "$details" ]] && echo -e "  ${YELLOW}$details${NC}"
    else
        echo -e "${RED}✗ $test_name: FAIL${NC}"
        [[ -n "$details" ]] && echo -e "  ${RED}$details${NC}"
    fi
}
