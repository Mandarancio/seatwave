export CARGO_TARGET_DIR ?= $(CURDIR)/river-seat-config/target

.PHONY: all check install clean

all:
	$(MAKE) -C jrwm jrwm
	cargo build --locked --release --manifest-path river-seat-config/Cargo.toml

check:
	$(MAKE) -C jrwm check
	cargo test --locked --manifest-path river-seat-config/Cargo.toml
	python3 -m unittest discover -s session -p 'test_*.py'

install:
	./install.sh

clean:
	$(MAKE) -C jrwm clean
	cargo clean --manifest-path river-seat-config/Cargo.toml --target-dir "$(CURDIR)/river-seat-config/target"
