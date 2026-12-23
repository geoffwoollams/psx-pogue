# Build environment for psx-pogue. Ubuntu 22.04, so the program runs on glibc 2.35 and later (2022 on). With a compiler for the
# PlayStation's own kind of processor, for OpenBIOS.
FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential ca-certificates cmake curl git ninja-build pkg-config python3 xz-utils \
    gcc-mipsel-linux-gnu libc6-dev-mipsel-cross \
    libasound2-dev libpulse-dev libpipewire-0.3-dev libudev-dev libdbus-1-dev \
    libdrm-dev libegl1-mesa-dev libgbm-dev libgl1-mesa-dev \
    libwayland-dev wayland-protocols libdecor-0-dev libxkbcommon-dev \
    libx11-dev libxcursor-dev libxext-dev libxfixes-dev libxi-dev libxrandr-dev libxss-dev libxtst-dev \
 && rm -rf /var/lib/apt/lists/*

# Rust, for pogue-overlay
ARG RUST=1.97.1
ENV RUSTUP_HOME=/opt/rustup CARGO_HOME=/opt/cargo PATH=/opt/cargo/bin:$PATH
RUN curl -fsSL https://sh.rustup.rs | sh -s -- -y --profile minimal --default-toolchain $RUST && chmod -R a+rX /opt
