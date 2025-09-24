# SPDX-License-Identifier: GPL-2.0-or-later
#
# Makefile for stalld tests
#
CC	:= gcc
CFLAGS	:= -g -Wall -pthread
LIBS	:= -lpthread

TEST_BINARIES = test01
TEST_SCRIPTS = test_backend_opts.sh test_logging_opts.sh test_monitoring_opts.sh run_all_tests.sh

all: $(TEST_BINARIES)

test01: test01.c
	$(CC) $(CFLAGS) -o test01 test01.c $(LIBS)

# Make test scripts executable
scripts: $(TEST_SCRIPTS)
	@for script in $(TEST_SCRIPTS); do \
		if [ -f $$script ]; then \
			chmod +x $$script; \
			echo "Made $$script executable"; \
		fi; \
	done

# Run command line argument tests
check: scripts
	@echo "Running stalld command line argument tests..."
	@./run_all_tests.sh

# Run all tests (including existing ones)
test: all check
	@echo "Running all tests..."
	@if [ -x ./test01 ]; then \
		echo "Running test01..."; \
		./test01; \
	fi

clean:
	@rm -f *.o *~ $(TEST_BINARIES)

.PHONY: all scripts check check-backend check-logging check-monitoring test clean
