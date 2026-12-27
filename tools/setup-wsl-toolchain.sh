#!/bin/sh
# OmniPad CE — set up the same toolchain as the Dockerfile inside a WSL/Ubuntu distro (run as root)
set -e

apt-get install -y -qq clang-18 lld-18 llvm-18 make curl >/dev/null

ln -sf /usr/bin/clang-18 /usr/local/bin/clang
ln -sf /usr/bin/clang++-18 /usr/local/bin/clang++
ln -sf /usr/bin/ld.lld-18 /usr/local/bin/ld.lld
if ! command -v llvm-config >/dev/null; then
    printf '#!/bin/sh\ncase "$1" in --bindir) echo /usr/lib/llvm-18/bin;; --version) echo 18.1.8;; *) exit 1;; esac\n' > /usr/local/bin/llvm-config
    chmod +x /usr/local/bin/llvm-config
fi

SDK=/opt/ps5-payload-sdk
# Built from source: v0.50, the latest release, has no kernel offsets for 14.23, 14.40 and 14.42
SDK_COMMIT=dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0
if [ "$(cat "$SDK/.commit" 2>/dev/null)" != "$SDK_COMMIT" ]; then
    tmp=$(mktemp -d)
    curl -sSfL "https://github.com/ps5-payload-dev/sdk/archive/$SDK_COMMIT.tar.gz" -o "$tmp/sdk.tar.gz"
    tar -xzf "$tmp/sdk.tar.gz" -C "$tmp"
    make -C "$tmp/sdk-$SDK_COMMIT" DESTDIR="$SDK" install >/dev/null
    echo "$SDK_COMMIT" > "$SDK/.commit"
    rm -rf "$tmp"
fi
echo "[+] toolchain ready, SDK at $SDK"
