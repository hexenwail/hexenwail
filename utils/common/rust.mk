# Shared utility ABI, matching engine_rs_archive(tools tools) in CMake.
# Include after the default goal. Use a separate Cargo output per target.
ifeq ($(TARGET_OS),win64)
RUST_TARGET ?= x86_64-pc-windows-gnu
else ifeq ($(TARGET_OS),win32)
RUST_TARGET ?= i686-pc-windows-gnu
endif
RUST_CRATE := $(UHEXEN2_TOP)/engine/rust
RUST_OUTPUT := $(RUST_CRATE)/target/tools
RUST_TOOLS := $(RUST_OUTPUT)/$(if $(RUST_TARGET),$(RUST_TARGET)/)release/libengine_rs.a
LDLIBS += $(RUST_TOOLS)

$(RUST_TOOLS): $(RUST_CRATE)/Cargo.toml $(RUST_CRATE)/Cargo.lock $(RUST_CRATE)/build.rs \
              $(wildcard $(RUST_CRATE)/src/*.rs) $(UHEXEN2_TOP)/engine/hexenworld/shared/hufffreq.h
	cargo build --offline --release --manifest-path $(RUST_CRATE)/Cargo.toml \
		--target-dir $(RUST_OUTPUT) $(if $(RUST_TARGET),--target $(RUST_TARGET)) --features tools
