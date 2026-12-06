# Build environment for util/mcs51_build.py. Installs:
# - SDCC (MCS51 files only), downloaded from a github.com/mdmower/sdcc release
# - binutils (objcopy, used by platforms/mcs51/sdcc_cc.py to convert .ihx to ELF)
# - clang and llvm-nm (used by sdcc_cc.py for weak definitions)
# - QMK CLI
#
# Build args: SDCC_VER is the release tag, and SDCC_SHA256 is the expected SHA-256 of
# sdcc-<SDCC_VER>-linux-amd64.tar.bz2 (the build fails if the checksum does not match).
# git is not installed: util/mcs51_build.py passes SKIP_GIT=yes, so version.h has QMK_VERSION "NA" (the default
# images do not contain it; VIA images contain its QMK_BUILDDATE).
# util/mcs51_build.py builds this image with the repo's requirements.txt as the only other file in the build context.
# It tags the image qmk-8051-mcs51:<hash> using the first 12 hex digits of the SHA-256 of this file and
# requirements.txt, so changing either file builds a new image.
# Keep SDCC_VER and SDCC_SHA256 in sync with util/mcs51_sdcc_install.py.
ARG SDCC_VER=4.6.5-r17322-96-g45cbaa261
ARG SDCC_SHA256=21ea69c017a3faa196e7b20a46575c2cd9e9825a39c122dbb861fde4f21a91dc

FROM debian:trixie-slim AS sdcc
ARG SDCC_VER
ARG SDCC_SHA256
ARG SDCC_URL=https://github.com/mdmower/sdcc/releases/download/${SDCC_VER}/sdcc-${SDCC_VER}-linux-amd64.tar.bz2
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates curl bzip2
RUN curl -fsSL -o /tmp/sdcc.tar.bz2 "${SDCC_URL}" \
    && echo "${SDCC_SHA256}  /tmp/sdcc.tar.bz2" | sha256sum -c - \
    && mkdir /tmp/sdcc && tar -xjf /tmp/sdcc.tar.bz2 -C /tmp/sdcc --strip-components=1
# Keep only the files an MCS51 build with --model-large uses.
RUN mkdir -p /opt/sdcc/bin /opt/sdcc/share/sdcc/lib && cd /tmp/sdcc \
    && cp bin/sdcc bin/sdcpp bin/sdas8051 bin/sdld /opt/sdcc/bin/ \
    && cp -r libexec /opt/sdcc/ \
    && cp -r share/sdcc/include /opt/sdcc/share/sdcc/ \
    && cp -r share/sdcc/lib/mcs51-large /opt/sdcc/share/sdcc/lib/

FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends binutils make python3 python3-venv \
        clang llvm \
    && rm -rf /var/lib/apt/lists/*
COPY --from=sdcc /opt/sdcc /opt/sdcc
COPY requirements.txt /tmp/req.txt
RUN python3 -m venv /opt/qmk && /opt/qmk/bin/pip install --no-cache-dir qmk -r /tmp/req.txt && rm /tmp/req.txt
ENV PATH=/opt/sdcc/bin:/opt/qmk/bin:$PATH QMK_HOME=/qmk
