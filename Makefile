# Top-level convenience wrapper. Prefer: source env.sh
SHELL := /bin/bash
BOARD ?= d1s-wireless-disk
export AIRDROP_BOARD := $(BOARD)
PY := python3

.PHONY: help env sdk driver refs host build pack flash clean distclean status

help:
	@echo "Targets:"
	@echo "  make host      install host build deps (sudo)"
	@echo "  make sdk       fetch Melis SDK + RISC-V toolchain"
	@echo "  make driver    fetch RTL8822CU USB vendor drivers"
	@echo "  make refs      fetch owl/opendrop/ESP32Drop/nekodrop references"
	@echo "  make build     build Melis for BOARD=$(BOARD)"
	@echo "  make pack      pack 16 MiB SPI NOR image (pack -a nor -n 16)"
	@echo "  make flash     show FEL NOR flashing instructions (scripts/flash.sh)"
	@echo "  make status    show toolchain/SDK/output status"

env:
	@echo "Run: source ./env.sh"

host:
	./scripts/setup-host.sh

sdk:
	./scripts/fetch-sdk.sh

driver:
	./scripts/fetch-driver.sh

refs:
	./scripts/fetch-airdrop-refs.sh

build:
	./scripts/build.sh -j$$(nproc)

pack:
	./scripts/pack.sh

flash:
	./scripts/flash.sh info

status:
	@echo "BOARD      = $(BOARD)"
	@echo -n "SDK        = "; [ -d sdk/d1s-melis ] && echo present || echo missing
	@echo -n "Toolchain  = "; find sdk/d1s-melis/toolchain -maxdepth 3 -name 'riscv64-unknown-elf-gcc' -printf '%p\n' 2>/dev/null | head -1 || true
	@echo -n "Vendor drv = "; [ -d drivers/rtl8822cu/vendor/thales/.git ] && echo present || echo missing
	@echo -n "Images     = "; find sdk/d1s-melis/out -name '*.img' 2>/dev/null | tr '\n' ' '; echo

clean:
	rm -rf out/*.log

distclean: clean
	-$(MAKE) -C sdk/d1s-melis clean 2>/dev/null || true
