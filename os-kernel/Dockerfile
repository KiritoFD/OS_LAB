FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake ninja-build git python3 qemu-system-arm \
    dosfstools mtools gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu \
    ca-certificates && rm -rf /var/lib/apt/lists/*
WORKDIR /os
COPY . /os
RUN ./scripts/setup-wsl.sh
CMD ["/bin/bash"]
