FROM ubuntu:24.04

RUN apt-get update && apt-get install -y \
    clang-18 \
    lld-18 \
    llvm-18 \
    make \
    curl \
    python3 \
    && rm -rf /var/lib/apt/lists/*

# Configure LLVM aliases
RUN ln -s /usr/bin/clang-18 /usr/local/bin/clang && \
    ln -s /usr/bin/clang++-18 /usr/local/bin/clang++ && \
    ln -s /usr/bin/ld.lld-18 /usr/local/bin/ld.lld && \
    printf '#!/bin/sh\ncase "$1" in --bindir) echo /usr/lib/llvm-18/bin;; --version) echo 18.1.3;; *) exit 1;; esac\n' > /usr/local/bin/llvm-config && \
    chmod +x /usr/local/bin/llvm-config

# Built from source: v0.50, the latest release, has no kernel offsets for 14.23, 14.40 and 14.42
ARG SDK_COMMIT=dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0
ENV PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
RUN mkdir -p /tmp/sdk && \
    curl -sSfL https://github.com/ps5-payload-dev/sdk/archive/${SDK_COMMIT}.tar.gz -o /tmp/sdk.tar.gz && \
    tar -xzf /tmp/sdk.tar.gz -C /tmp/sdk && \
    make -C /tmp/sdk/sdk-${SDK_COMMIT} DESTDIR=${PS5_PAYLOAD_SDK} install && \
    rm -rf /tmp/sdk*

WORKDIR /work
CMD ["make", "ps5"]
