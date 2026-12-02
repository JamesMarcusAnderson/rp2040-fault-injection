# Makefile — AutistAudit fault-injection engine (aafi).
#
# Host build (this machine): the PIO assembler, the host CLI, and the
# full test suite. The firmware is built for the host test harness
# too (test_firmware, with the HAL stubbed). The real RP2040 ELF is a
# separate target that skips gracefully when no ARM cross-compiler is
# installed.
#
#   make          build the assembler, the tool, and all tests
#   make test     build everything and run the whole suite
#   make firmware-elf
#                 build the RP2040 ELF (needs arm-none-eabi-gcc)
#   make clean    remove build products

CC ?= cc
CFLAGS = -std=c11 -O2 -Wall -Wextra -Werror -pedantic -Iinclude -Ibuild
LDFLAGS = -lm

BIN = bin
BUILD = build

PIOASM = $(BIN)/aafi_pioasm
PIO_PROGRAM_H = $(BUILD)/aafi_pio_program.h
TOOL = $(BIN)/aafi_tool

TOOL_SRCS = src/aafi_aes.c src/aafi_trace.c src/aafi_cpa.c \
            src/aafi_seq.c src/aafi_piosim.c src/aafi_serial.c \
            src/aafi_tool.c

TESTS = test_aes test_pioasm test_piosim test_cpa test_seq \
        test_firmware test_serial
TEST_BINS = $(TESTS:%=$(BIN)/%)

.PHONY: all test firmware-elf clean

all: $(PIOASM) $(PIO_PROGRAM_H) $(TOOL) $(TEST_BINS)

$(BIN):
	mkdir -p $(BIN)

$(BUILD):
	mkdir -p $(BUILD)

$(PIOASM): tools/aafi_pioasm.c | $(BIN)
	$(CC) $(CFLAGS) -o $@ tools/aafi_pioasm.c

$(PIO_PROGRAM_H): pio/aafi_glitch.pio $(PIOASM) | $(BUILD)
	$(PIOASM) pio/aafi_glitch.pio $(PIO_PROGRAM_H)

$(TOOL): $(TOOL_SRCS) $(PIO_PROGRAM_H) | $(BIN)
	$(CC) $(CFLAGS) -o $@ $(TOOL_SRCS) $(LDFLAGS)

# ---- tests ----

$(BIN)/test_aes: tests/test_aes.c src/aafi_aes.c | $(BIN)
	$(CC) $(CFLAGS) -o $@ tests/test_aes.c src/aafi_aes.c

$(BIN)/test_pioasm: tests/test_pioasm.c $(PIOASM) | $(BIN)
	$(CC) $(CFLAGS) -o $@ tests/test_pioasm.c

$(BIN)/test_piosim: tests/test_piosim.c src/aafi_piosim.c \
		$(PIO_PROGRAM_H) | $(BIN)
	$(CC) $(CFLAGS) -o $@ tests/test_piosim.c src/aafi_piosim.c

$(BIN)/test_cpa: tests/test_cpa.c src/aafi_aes.c src/aafi_trace.c \
		src/aafi_cpa.c | $(BIN)
	$(CC) $(CFLAGS) -o $@ tests/test_cpa.c src/aafi_aes.c \
		src/aafi_trace.c src/aafi_cpa.c $(LDFLAGS)

$(BIN)/test_seq: tests/test_seq.c src/aafi_seq.c src/aafi_piosim.c \
		$(PIO_PROGRAM_H) | $(BIN)
	$(CC) $(CFLAGS) -o $@ tests/test_seq.c src/aafi_seq.c \
		src/aafi_piosim.c

$(BIN)/test_firmware: tests/test_firmware.c src/aafi_firmware.c \
		$(PIO_PROGRAM_H) | $(BIN)
	$(CC) $(CFLAGS) -DAAFI_HOST_TEST -o $@ tests/test_firmware.c \
		src/aafi_firmware.c

$(BIN)/test_serial: tests/test_serial.c src/aafi_serial.c | $(BIN)
	$(CC) $(CFLAGS) -o $@ tests/test_serial.c src/aafi_serial.c

test: all
	@echo "== aafi test suite =="
	@fail=0; \
	for t in $(TESTS); do \
		./$(BIN)/$$t || fail=1; \
	done; \
	if [ $$fail -eq 0 ]; then \
		echo "ALL TESTS PASSED"; \
	else \
		echo "TESTS FAILED"; exit 1; \
	fi

# ---- RP2040 firmware ELF (cross-compile; skips if no toolchain) ----

ARM_CC = arm-none-eabi-gcc
ARM_CFLAGS = -std=c11 -O2 -Wall -Wextra -Werror -pedantic \
             -mcpu=cortex-m0plus -mthumb -ffreestanding -nostdlib \
             -Iinclude -Ibuild

firmware-elf: $(PIO_PROGRAM_H)
	@if command -v $(ARM_CC) >/dev/null 2>&1; then \
		echo "building RP2040 firmware ELF"; \
		$(ARM_CC) $(ARM_CFLAGS) -T linker/aafi_rp2040.ld \
			-o $(BIN)/aafi_firmware.elf \
			src/aafi_firmware.c src/aafi_startup.c; \
		arm-none-eabi-size $(BIN)/aafi_firmware.elf; \
	else \
		echo "arm-none-eabi-gcc not found: skipping firmware ELF"; \
		echo "install the ARM toolchain (arm-none-eabi-gcc) and re-run"; \
	fi

clean:
	rm -rf $(BIN) $(BUILD)
