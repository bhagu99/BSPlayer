# Reproducible build environment for TinyMusicOS (Buildroot host requirements).
#
#   docker build -t tinymusicos-builder .
#   docker run --rm -t -u "$(id -u):$(id -g)" -e HOME=/tmp \
#       -v "$PWD:/work" -w /work tinymusicos-builder ./build.sh
FROM debian:bookworm-slim

ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8 LC_ALL=C.UTF-8

RUN apt-get update && apt-get install -y --no-install-recommends \
        bash bc binutils build-essential bzip2 ca-certificates cpio curl file \
        g++ gcc git gzip libncurses-dev make patch perl python3 rsync sed \
        tar unzip wget xz-utils zip cmake ccache \
    && rm -rf /var/lib/apt/lists/*

# Buildroot refuses to run with "." in PATH and prefers a non-root user; the
# container is normally started with -u "$(id -u):$(id -g)".
RUN useradd -m -u 1000 builder
WORKDIR /work
CMD ["./build.sh"]
