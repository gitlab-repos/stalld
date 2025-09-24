#!/bin/bash
#
# Unified Test Framework for stalld
# SPDX-License-Identifier: GPL-2.0-or-later
#
# This script provides a unified entry point for all stalld tests
# It can run all tests or individual test suites
#

set -euo pipefail

SCRIPT_DIR=$(dirname "${BASH_SOURCE[0]}")
source "$SCRIPT_DIR/utils.sh"

TOTAL_SUITES=0
PASSED_SUITES=0
FAILED_SUITES=0
SKIPPED_SUITES=0

declare -A TEST_SUITES
TEST_SUITES["logging"]="${SCRIPT_DIR}/test_logging_opts.sh"
TEST_SUITES["backend"]="${SCRIPT_DIR}/test_backend_opts.sh"
TEST_SUITES["monitoring"]="${SCRIPT_DIR}/test_monitoring_opts.sh"

declare -A SUITE_DESCRIPTIONS
SUITE_DESCRIPTIONS["logging"]="Logging Options Test Suite"
SUITE_DESCRIPTIONS["backend"]="Backend Options Test Suite"
SUITE_DESCRIPTIONS["monitoring"]="Monitoring Options Test Suite"

run_test_suite() {
    local suite_name="$1"
    local test_script="$2"
    local description="$3"

    TOTAL_SUITES=$((TOTAL_SUITES + 1))

    log_subheader "Running $description"
    log_info "Test script: $test_script"

    if [[ ! -f "$test_script" ]]; then
        log_error "Test script not found: $test_script"
        FAILED_SUITES=$((FAILED_SUITES + 1))
        return 1
    fi

    if [[ ! -x "$test_script" ]]; then
        log_info "Making test script executable: $test_script"
        chmod +x "$test_script"
    fi

    local start_time=$(date +%s)
    if "$test_script"; then
        local end_time=$(date +%s)
        local duration=$((end_time - start_time))
        log_success "$description completed successfully (${duration}s)"
        log_subheader "End $description"
        PASSED_SUITES=$((PASSED_SUITES + 1))
        return 0
    else
        local end_time=$(date +%s)
        local duration=$((end_time - start_time))
        log_error "$description failed (${duration}s)"
        log_subheader "End $description"
        FAILED_SUITES=$((FAILED_SUITES + 1))
        return 1
    fi
}

check_framework_prerequisites() {
    log_info "Checking framework prerequisites..."

    if [[ ! -x "${SCRIPT_DIR}/../stalld" ]]; then
        log_error "stalld binary not found. Please build stalld first with 'make'"
        return 1
    fi

    local missing_tools=()
    if ! command -v grep >/dev/null 2>&1; then
        missing_tools+=("grep")
    fi

    if ! command -v kill >/dev/null 2>&1; then
        missing_tools+=("kill")
    fi

    if [[ ${#missing_tools[@]} -gt 0 ]]; then
        log_error "Missing required tools: ${missing_tools[*]}"
        return 1
    fi

    log_success "Framework prerequisites check passed"
    return 0
}

print_framework_summary() {
    echo
    log_header "Test Suite Summary"
    echo "Total test suites: $TOTAL_SUITES"
    echo -e "Passed: ${GREEN}$PASSED_SUITES${NC}"
    echo -e "Failed: ${RED}$FAILED_SUITES${NC}"
    echo -e "Skipped: ${CYAN}$SKIPPED_SUITES${NC}"

    if [[ $FAILED_SUITES -eq 0 ]]; then
        log_success "All test suites passed!"
        return 0
    else
        log_error "$FAILED_SUITES test suite(s) failed!"
        return 1
    fi
}

# Function to list available test suites
list_test_suites() {
    echo "Available test suites:"
    for suite_name in "${!TEST_SUITES[@]}"; do
        echo "  $suite_name - ${SUITE_DESCRIPTIONS[$suite_name]}"
    done
}

# Function to show usage
show_usage() {
    echo "Usage: $0 [OPTIONS] [TEST_SUITE]"
    echo
    echo "Unified test framework for stalld"
    echo
    echo "Options:"
    echo "  -h, --help     Show this help message"
    echo "  -l, --list     List available test suites"
    echo
    echo "Test Suites:"
    for suite_name in "${!TEST_SUITES[@]}"; do
        echo "  $suite_name    ${SUITE_DESCRIPTIONS[$suite_name]}"
    done
    echo
    echo "Examples:"
    echo "  $0                    # Run all test suites"
    echo "  $0 logging            # Run only logging test suite"
    echo "  $0 backend monitoring # Run backend and monitoring test suites"
}

# Parse command line arguments
VERBOSE=false
SPECIFIC_SUITES=()

while [[ $# -gt 0 ]]; do
    case $1 in
        -h|--help)
            show_usage
            exit 0
            ;;
        -l|--list)
            list_test_suites
            exit 0
            ;;
        logging|backend|monitoring)
            SPECIFIC_SUITES+=("$1")
            shift
            ;;
        *)
            log_error "Unknown option or test suite: $1"
            echo
            show_usage
            exit 1
            ;;
    esac
done

# Main execution
main() {
    local start_time=$(date +%s)

    log_header "stalld Unified Test Framework"
    echo -e "${BLUE}Starting test execution at $(date)${NC}"
    echo

    if ! check_framework_prerequisites; then
        exit 1
    fi

    echo

    local suites_to_run=()

    if [[ ${#SPECIFIC_SUITES[@]} -gt 0 ]]; then
        log_info "Running specific test suites: ${SPECIFIC_SUITES[*]}"
        for suite in "${SPECIFIC_SUITES[@]}"; do
            if [[ -v TEST_SUITES["$suite"] ]]; then
                suites_to_run+=("$suite")
            else
                log_error "Unknown test suite: $suite"
                echo
                list_test_suites
                exit 1
            fi
        done
    else
        log_info "No specific test suite specified, running all test suites"
        for suite in "${!TEST_SUITES[@]}"; do
            suites_to_run+=("$suite")
        done
    fi

    log_info "Test suites to run: ${suites_to_run[*]}"

    IFS=$'\n' suites_to_run=($(sort <<<"${suites_to_run[*]}"))
    unset IFS

    for suite_name in "${suites_to_run[@]}"; do
        run_test_suite "$suite_name" "${TEST_SUITES[$suite_name]}" "${SUITE_DESCRIPTIONS[$suite_name]}"
        echo
    done

    local end_time=$(date +%s)
    local total_duration=$((end_time - start_time))

    print_framework_summary
    echo
    echo -e "${BLUE}Total execution time: ${total_duration}s${NC}"
    echo -e "${BLUE}Test execution completed at $(date)${NC}"

    if [[ $FAILED_SUITES -gt 0 ]]; then
        exit 1
    else
        exit 0
    fi
}

main "$@"