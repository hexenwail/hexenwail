# The per-directory Make targets delegate to the same crate as CMake.
ifeq ($(W64BUILD),1)
RUST_TARGET ?= x86_64-pc-windows-gnu
else ifeq ($(W32BUILD),1)
RUST_TARGET ?= i686-pc-windows-gnu
endif
ifneq ($(findstring windows,$(RUST_TARGET)),)
exe_ext := .exe
else ifeq ($(OS),Windows_NT)
exe_ext := .exe
endif
crate := $(UTILS_TOP)/rust
profile := $(if $(DEBUG),debug,release)
bins := $(addsuffix $(exe_ext),$(TOOLS))
.PHONY: all clean distclean $(bins)
all: $(bins)
$(bins):
	cargo build --offline --locked $(if $(DEBUG),,--release) --manifest-path $(crate)/Cargo.toml \
		--target-dir $(crate)/target $(if $(RUST_TARGET),--target $(RUST_TARGET)) --bin $(basename $@)
	cp $(crate)/target/$(if $(RUST_TARGET),$(RUST_TARGET)/)$(profile)/$@ $@
clean:
	rm -f *.o core
distclean: clean
	rm -f $(bins)
