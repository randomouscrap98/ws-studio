PYTHON ?= python3
# Config/width workers for the oracle and test harnesses. JOBS=1 restores
# serial runs. Make itself is not invoked with -j, so this is the only knob.
JOBS ?= $(shell nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)

WSC_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT_DIR := $(WSC_DIR)..
GBVM_CORE := $(ROOT_DIR)/appData/engine/gbvm/src/core
GBVM_INCLUDE := $(ROOT_DIR)/appData/engine/gbvm/include

HOST_CC ?= cc
HOST_CFLAGS := -std=gnu99 -Wall -Wextra -Werror=pointer-to-int-cast \
	-Werror=int-to-pointer-cast -fsanitize=address,undefined \
	-fno-omit-frame-pointer -fno-builtin -Wno-unknown-pragmas \
	-Wno-pointer-sign -DNINTENDO
S2C := $(WSC_DIR)tools/s2c.py
# Every config in wsc/oracle/ is run. platform.json is the GB-only jump trace
# used by gb-platform-smoke; gbdiff --all runs that one in --platform-smoke mode.
S2C_TEST_SRCS := $(WSC_DIR)tests/scripts/s2c_main.s $(WSC_DIR)tests/scripts/s2c_far.s
S2C_TEST_DIR := $(WSC_DIR)build/scripts_test
S2C_TEST_C := $(S2C_TEST_DIR)/s2c_test.c
S2C_TEST_H := $(S2C_TEST_DIR)/s2c_test.h

HOST_INCLUDES := -I$(WSC_DIR)host/include -I$(GBVM_INCLUDE) -I$(S2C_TEST_DIR)
HOST_BIN := $(WSC_DIR)build/vmtest
HOST_SRCS := $(GBVM_CORE)/vm.c $(GBVM_CORE)/vm_dispatch.c \
	$(WSC_DIR)host/vm_host.c $(WSC_DIR)vmtest/vmtest.c $(S2C_TEST_C)
HOST_DEPS := $(HOST_SRCS) $(GBVM_INCLUDE)/vm.h $(WSC_DIR)vmtest/vm_bytecode.h

.PHONY: accept test test-negative wsrun gb-core gb-oracle gb-platform-smoke \
	apu-oracle audio-oracle parallax-visual vertical-visual vertical-switch \
	gb-mode host-test gen-dispatch aad-check aad-check-test \
	s2c-check s2c-equiv d2c-equiv reproducible product editor-build doctor

# Build a product ROM from an exported project. The CLI command `make:wsc`
# does the export itself; this target is the scripted entry point for tests.
PROJECT ?= $(ROOT_DIR)/appData/templates/gbs2/project.gbsproj
PRODUCT_ROM ?= $(WSC_DIR)build/product/product.wsc
PRODUCT_STATE ?= $(WSC_DIR)build/product/state
product:
	$(WSC_DIR)tools/build_product.sh $(PROJECT) $(PRODUCT_ROM) $(PRODUCT_STATE)

accept:
	$(PYTHON) $(WSC_DIR)tools/accept.py --jobs $(JOBS)

# Editor Build (build worker entry) must give the same ROM as make:wsc.
editor-build:
	cd $(ROOT_DIR) && WSC_EDITOR_BUILD_TEST=1 npx jest test/wsc-integration

# Doctor (toolchain, Mesen, fixture build, headless smoke test) must pass.
doctor:
	cd $(ROOT_DIR) && WSC_DOCTOR_TEST=1 npx jest test/wsc-integration/doctor.test.ts

reproducible:
	$(WSC_DIR)tools/reproducibility_check.sh

wsrun:
	$(MAKE) -C $(WSC_DIR)tools/wsrun

gb-core:
	bash $(WSC_DIR)tools/wsrun/fetch-gb-core.sh

gb-oracle: wsrun gb-core
	$(PYTHON) $(WSC_DIR)tools/gbdiff.py --all --jobs $(JOBS)

gb-platform-smoke: wsrun gb-core
	$(PYTHON) $(WSC_DIR)tools/gbdiff.py --config $(WSC_DIR)oracle/platform.json \
		--platform-smoke

# Compare the C hUGE port's virtual APU writes with the GB driver's NRxx
# writes, one hUGE song tick at a time.  Every config in wsc/oracle/apu/ runs.
apu-oracle: wsrun gb-core
	$(MAKE) -C $(WSC_DIR)gamerom
	$(PYTHON) $(WSC_DIR)tools/apu_oracle.py --all --jobs $(JOBS)

# Compare captured GB and WSC audio per 64 Hz driver tick: fundamental
# pitch (autocorrelation-lag scale) and amplitude envelope, for solo
# channels, the mix and three sound effects.
audio-oracle: wsrun gb-core
	$(MAKE) -C $(WSC_DIR)gamerom
	$(PYTHON) $(WSC_DIR)tools/audio_oracle.py --all

# Captures GB and WSC frames at a few ticks and checks each parallax band's
# horizontal offset against the GB reference render.
parallax-visual: wsrun gb-core
	$(PYTHON) $(WSC_DIR)tools/parallax_visual.py \
		--config $(WSC_DIR)oracle/platform-parallax.json

# Capture the physical frame, rotate it back to the logical 144x224 view and
# compare it exactly with a reference render at the RAM camera position.
vertical-visual: wsrun
	$(MAKE) -C $(WSC_DIR)gamerom
	$(PYTHON) $(WSC_DIR)tools/vertical_visual.py --boot 2 \
		--scene scene_sample_town --start-x 112 --start-y 328 \
		--ticks 100,200,300
	$(PYTHON) $(WSC_DIR)tools/vertical_visual.py --boot 12 \
		--scene scene_deeper_underground --start-x 40 --start-y 32 \
		--ticks 100,200,300

# Horizontal -> vertical -> horizontal mid-scene at 224 px and 160 px; frame
# check each phase and compare the world state with a no-switch control run.
# The 160 px run also checks that the switch returns to 160 px, not 224 px.
vertical-switch: wsrun
	$(MAKE) -C $(WSC_DIR)gamerom
	$(PYTHON) $(WSC_DIR)tools/vertical_switch.py

# GB-compatible 160 px mode: every sampled frame must have the plain border
# outside the centred logical screen, and a walking frame must match the
# normal 160 px scene reference inside it.
gb-mode: wsrun
	$(MAKE) -C $(WSC_DIR)gamerom
	$(PYTHON) $(WSC_DIR)tools/gb_mode_visual.py

# gcc-ia16 can emit AAD/AAM with a non-10 immediate, which the V30MZ
# mis-executes.  Every gamerom/product ELF is checked by its build; this
# target checks the current test image directly.
aad-check:
	$(PYTHON) $(WSC_DIR)tools/aad_check.py $(WSC_DIR)gamerom/build/gamerom.elf

# Throwaway objects: a planted AAD 5 must fail, AAD/AAM 10 must pass.
aad-check-test:
	$(WSC_DIR)tools/aad_check_test.sh

test: wsrun aad-check-test vertical-switch
	cd $(WSC_DIR) && WSC_FPS=60 $(PYTHON) tests/run.py --jobs $(JOBS)

test-negative: wsrun
	cd $(WSC_DIR) && $(PYTHON) tests/run.py --expect-fail tests/_negative/*

gen-dispatch:
	$(PYTHON) $(WSC_DIR)tools/gen_dispatch.py --check

s2c-check:
	$(PYTHON) $(WSC_DIR)tools/s2c_check.py

# Run the Python oracle and the TypeScript port on every script set the repo
# has and compare every output file byte for byte.
s2c-equiv:
	$(PYTHON) $(WSC_DIR)tools/s2c_equiv.py

# Same project sets, but comparing the d2c data-tree output.
d2c-equiv:
	$(PYTHON) $(WSC_DIR)tools/d2c_equiv.py

$(S2C_TEST_C) $(S2C_TEST_H): $(S2C_TEST_SRCS) $(S2C) $(GBVM_INCLUDE)/vm.i $(GBVM_INCLUDE)/macro.i
	@mkdir -p $(S2C_TEST_DIR)
	$(PYTHON) $(S2C) --include $(GBVM_INCLUDE) --out $(S2C_TEST_DIR) \
		--name s2c_test --bank s2c_far=2 $(S2C_TEST_SRCS)

$(HOST_BIN): $(HOST_DEPS)
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) $(HOST_INCLUDES) -o $@ $(HOST_SRCS)

host-test: gen-dispatch $(HOST_BIN)
	$(HOST_BIN)
