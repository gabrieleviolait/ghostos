PROJECT=ghostos
BUILD=build
ISO_DIR=iso
BOOT=boot/boot.asm
KERNEL=kernel/kernel.asm
PYTHON?=python3
QEMU?=qemu-system-i386
QEMU_CPU?=max
TOR_PATH?=
PAGES=$(wildcard pages/*.GHT)
GEX_PROGRAMS=$(BUILD)/HELLO.GEX
IMG=$(BUILD)/$(PROJECT).img
ISO=$(BUILD)/$(PROJECT).iso

.PHONY: all clean run run-iso iso img check-img check-iso

all: iso

$(BUILD):
	mkdir -p $(BUILD)

check-img:
	@command -v nasm >/dev/null || (echo "Missing nasm. Install with: sudo apt install nasm" && exit 1)
	@command -v $(PYTHON) >/dev/null || (echo "Missing $(PYTHON). Set PYTHON=python if needed." && exit 1)

check-iso:
	@command -v xorriso >/dev/null || (echo "Missing xorriso. Install with: sudo apt install xorriso" && exit 1)

$(BUILD)/HELLO.GEX: programs/hello_gex.asm | $(BUILD)
	nasm -f bin $< -o $@

img: $(BUILD) check-img $(GEX_PROGRAMS)
	nasm -f bin $(BOOT) -o $(BUILD)/boot.bin
	nasm -f bin -w-label-redef-late $(KERNEL) -o $(BUILD)/kernel.bin
	$(PYTHON) tools/mkfat12.py $(IMG) $(BUILD)/boot.bin $(BUILD)/kernel.bin $(PAGES) $(GEX_PROGRAMS) $(TOR_PATH)
	@echo "Created $(IMG)"

iso: img check-iso
	mkdir -p $(ISO_DIR)
	cp $(IMG) $(ISO_DIR)/$(PROJECT).img
	xorriso -as mkisofs -quiet -o $(ISO) -b $(PROJECT).img $(ISO_DIR)
	@echo "Created $(ISO)"

run: img
	$(QEMU) -cpu $(QEMU_CPU) \
		-drive file=$(IMG),format=raw,if=floppy \
		-boot a \
		-vga std \
		-netdev user,id=n0 \
		-device rtl8139,netdev=n0

run-dump: img
	$(QEMU) -cpu $(QEMU_CPU) \
		-drive file=$(IMG),format=raw,if=floppy \
		-boot a \
		-vga std \
		-netdev user,id=n0 \
		-device rtl8139,netdev=n0 \
		-object filter-dump,id=f1,netdev=n0,file=$(BUILD)/ghostos.pcap

.PHONY: test-crypto
test-crypto: $(BUILD)
	nasm -f elf32 tests/crypto_record.asm -o $(BUILD)/crypto_record.o
	ld -m elf_i386 -o $(BUILD)/crypto_record $(BUILD)/crypto_record.o
	$(BUILD)/crypto_record
	@echo "GhostTLS crypto record tests passed"
	nasm -f elf32 tests/ed25519.asm -o $(BUILD)/ed25519.o
	ld -m elf_i386 -o $(BUILD)/ed25519 $(BUILD)/ed25519.o
	$(BUILD)/ed25519
	@echo "Ed25519 and SHA-512 tests passed"

.PHONY: test-tcp
test-tcp: img
	$(PYTHON) tests/qemu_tcp.py --qemu "$(QEMU)"

.PHONY: test-tls
test-tls: img
	$(PYTHON) -B tests/qemu_tls.py --qemu "$(QEMU)"

.PHONY: test-ntor
test-ntor: img
	$(PYTHON) -B tests/qemu_ntor.py --qemu "$(QEMU)"

.PHONY: test-tor-channel
test-tor-channel: img
	$(PYTHON) -B tests/qemu_tor.py --qemu "$(QEMU)"

.PHONY: test-tor-circuit
test-tor-circuit: img
	$(PYTHON) -B tests/qemu_tor_circuit.py --qemu "$(QEMU)"
