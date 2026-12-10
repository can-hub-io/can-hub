# can-hub — build entry points. Thin wrapper over cmake.
#
#   make release [ARCH=x86_64|armhf|arm64]   Optimized build (-O2).
#   make debug   [ARCH=...]                  Debug build (-O0 -g).
#   make install [ARCH=...] [PREFIX=...]     Install release binaries.
#   make deb     [ARCH=...]                  .deb packages: can-hub (hub+cli),
#                                            can-hub-agent, can-hub-client.
#   make static  [ARCH=armv7|arm64|x86_64]   Fully static edge binaries
#                                            (agent/client/cli, musl, docker).
#   make deb-debug [ARCH=armv7|arm64|x86_64] Static debug agent .deb (-O0 -g,
#                                            unstripped, musl, docker).
#   make test                                Build + run host unit tests (CEST).
#   make interop [ARCH=x86_64|arm64]         Current build against the last OpenSSL
#                                            release: quic/tls both ways, forced suites.
#   make bump VERSION=x.y.z                   Set the version across C, Python, Rust.
#   make clean                               Remove build trees.

CMAKE ?= cmake
GENERATOR ?= Ninja
ARCH ?= x86_64
PREFIX ?= /usr/local

_TOOLCHAIN := $(abspath cmake/toolchain-$(ARCH).cmake)
_BUILD_RELEASE := build/$(ARCH)/release
_BUILD_DEBUG := build/$(ARCH)/debug
_BUILD_DEB := build/$(ARCH)/package
_BUILD_TEST := build/test
_SANITIZERS := -fsanitize=address,undefined -fno-omit-frame-pointer -g
_CEST_RUNNER := test/vendor/cest-runner_linux_x86_64
INTEROP_BASELINE := 0.3.0
_BUILD_INTEROP := build/interop/v$(INTEROP_BASELINE)-$(ARCH)
_INTEROP_URL := https://github.com/can-hub-io/can-hub/releases/download/v$(INTEROP_BASELINE)/can-hub-v$(INTEROP_BASELINE)-linux-$(ARCH)-static.tar.gz

.PHONY: release debug install deb static deb-debug test interop e2e e2e-image web-daemon windows bump clean

_BUILD_WINDOWS := build/mingw-x86_64/release

# libcanhub + canhub-dump + canhub-txn for x86_64 Windows (tcp/tls/quic). Needs an
# llvm-mingw or mingw-w64 toolchain in PATH or CAN_HUB_MINGW_ROOT.
windows:
	$(CMAKE) -B $(_BUILD_WINDOWS) \
	         -G $(GENERATOR) \
	         -DCMAKE_BUILD_TYPE=Release \
	         -DCMAKE_TOOLCHAIN_FILE=$(abspath cmake/toolchain-mingw-x86_64.cmake)
	$(CMAKE) --build $(_BUILD_WINDOWS)

_E2E_IMAGE := can-hub-bench
E2E_SUITE ?= tests

release:
	$(CMAKE) -B $(_BUILD_RELEASE) \
	         -G $(GENERATOR) \
	         -DCMAKE_BUILD_TYPE=Release \
	         -DCMAKE_TOOLCHAIN_FILE=$(_TOOLCHAIN) \
	         -DCMAKE_INSTALL_PREFIX=$(PREFIX)
	$(CMAKE) --build $(_BUILD_RELEASE)

debug:
	$(CMAKE) -B $(_BUILD_DEBUG) \
	         -G $(GENERATOR) \
	         -DCMAKE_BUILD_TYPE=Debug \
	         -DCMAKE_TOOLCHAIN_FILE=$(_TOOLCHAIN) \
	         -DCMAKE_INSTALL_PREFIX=$(PREFIX)
	$(CMAKE) --build $(_BUILD_DEBUG)

install: release
	$(CMAKE) --install $(_BUILD_RELEASE)

# Per-binary .deb packages (can-hub, can-hub-agent, can-hub-cli, can-hub-client),
# each its own package via CPack components. Separate build tree so the cached
# packaging options never leak into a plain release build. Output in $(_BUILD_DEB).
deb:
	$(CMAKE) -B $(_BUILD_DEB) \
	         -G $(GENERATOR) \
	         -DCMAKE_BUILD_TYPE=Release \
	         -DCMAKE_TOOLCHAIN_FILE=$(_TOOLCHAIN) \
	         -DCMAKE_INSTALL_PREFIX=/usr \
	         -DCAN_HUB_PACKAGING=ON
	$(CMAKE) --build $(_BUILD_DEB)
	cd $(_BUILD_DEB) && cpack -G DEB

# Fully static edge binaries; ARCH=armv7|arm64|x86_64 (pins live in the Dockerfile).
static:
	docker build -f docker/static.Dockerfile --build-arg ARCH=$(ARCH) --output dist/$(ARCH) .

# Static debug agent .deb only (-O0 -g, unstripped). Reuses the static build's
# cached toolchain/gnutls layers; ARCH=armv7|arm64|x86_64. Same package name as
# the release agent, so `dpkg -i` reinstalls over an existing install.
deb-debug:
	docker build -f docker/static-debug.Dockerfile --build-arg ARCH=$(ARCH) --output dist/$(ARCH)-debug .

test:
	$(CMAKE) -B $(_BUILD_TEST) test/ \
	         -G $(GENERATOR) \
	         -DCMAKE_BUILD_TYPE=Debug \
	         -DCMAKE_TOOLCHAIN_FILE=$(abspath cmake/toolchain-x86_64.cmake) \
	         -DCMAKE_C_FLAGS="$(_SANITIZERS)" \
	         -DCMAKE_CXX_FLAGS="$(_SANITIZERS)" \
	         -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
	$(CMAKE) --build $(_BUILD_TEST)
	@chmod +x $(_CEST_RUNNER)
	LSAN_OPTIONS=suppressions=$(abspath test/lsan.supp) \
	UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
	$(_CEST_RUNNER) $(_BUILD_TEST)

# Interop against the last release built on OpenSSL: its static binaries are the
# foreign TLS/QUIC stack, and openssl s_client forces each TLS 1.3 suite.
interop: release
	@test -x $(_BUILD_INTEROP)/can-hub || { mkdir -p $(_BUILD_INTEROP) && \
	    curl -sSfL $(_INTEROP_URL) | tar xz -C $(_BUILD_INTEROP); }
	INTEROP_CURRENT_BIN=$(abspath $(_BUILD_RELEASE)) INTEROP_BASELINE_BIN=$(abspath $(_BUILD_INTEROP)) \
	    python3 -m pytest test/interop

# End-to-end bench (Robot Framework). One privileged container: vcan + per-Server
# network namespaces + netem. Needs the release binaries and the host modules.
e2e-image:
	docker build -f test/e2e/docker/Dockerfile -t $(_E2E_IMAGE) test/e2e/docker

web-daemon:
	cd web/daemon && cargo build --release

e2e: release web-daemon e2e-image
	docker run --rm --privileged \
	    -v /lib/modules:/lib/modules:ro \
	    -v $(abspath .):/work \
	    -e CAN_HUB_WEB_BIN=/work/web/daemon/target/release/can-hub-web \
	    $(_E2E_IMAGE) \
	    robot --outputdir /work/build/e2e $(E2E_SUITE)

# Single source of the project version is the manifests that must agree
# (C/CMake, Python wheel, Rust web daemon and its lock, and the OpenAPI contract
# the daemon serves). Keep them in lockstep here so a release tag never ships a
# stale wheel version or a spec that claims an older API.
bump:
	@test -n "$(VERSION)" || { echo "usage: make bump VERSION=x.y.z"; exit 1; }
	sed -i 's/\(project(can_hub VERSION \)[0-9.]\+/\1$(VERSION)/' CMakeLists.txt
	sed -i 's/^version = ".*"/version = "$(VERSION)"/' python/pyproject.toml
	sed -i 's/^version = ".*"/version = "$(VERSION)"/' web/daemon/Cargo.toml
	perl -0pi -e 's/(name = "can-hub-web"\nversion = ")[0-9.]+(")/$${1}$(VERSION)$${2}/' web/daemon/Cargo.lock
	perl -0pi -e 's/(info:\n(?:.*\n)*?  version: )[0-9.]+/$${1}$(VERSION)/' web/openapi.yaml
	@echo "version set to $(VERSION):"
	@grep -nE 'project\(can_hub VERSION|^version = ' CMakeLists.txt python/pyproject.toml web/daemon/Cargo.toml
	@grep -nE '^  version: ' web/openapi.yaml

clean:
	rm -rf build/
