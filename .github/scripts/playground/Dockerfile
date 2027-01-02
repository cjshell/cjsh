ARG ALPINE=alpine:3.23.8@sha256:469c9ea410b9215eaee7976ba6c0639039b444be8e5d638f7abbada189971eb2
FROM --platform=$BUILDPLATFORM $ALPINE AS packages
ARG BUILDARCH
COPY debian-${BUILDARCH}.sha256 /packages.sha256
# Debian deletes old packages from its mirrors. Its snapshot archive keeps every version.
RUN set -eu; \
    snapshot=https://snapshot.debian.org/archive/\\1/20261230T000000Z/; \
    mkdir /deb; cd /deb; \
    while read -r digest url; do \
        file=${url##*/}; \
        wget -q -O "$file" "$url" || \
            wget -q -O "$file" "$(echo "$url" | sed -E "s#https://deb.debian.org/([^/]+)/#$snapshot#")"; \
        printf '%s  %s\n' "$digest" "$file" | sha256sum -c -; \
    done < /packages.sha256

# Build the 32-bit guest kernel with a native compiler, including on ARM hosts.
FROM --platform=$BUILDPLATFORM debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979 AS linux
RUN --network=none --mount=from=packages,source=/deb,target=/packages \
    apt-get --no-install-recommends -y install /packages/*.deb
ADD --checksum=sha256:d11c81147c62c5e79497a5b21c53e157cc76ffca768b677f52d8433664896536 \
    https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.18.71.tar.xz /linux.tar.xz
WORKDIR /linux
COPY linux.config .
# Publish the exact source tree we build. Omit unrelated devices and architectures to fit GitHub Pages.
RUN tar xf /linux.tar.xz --strip-components=1 && \
    find arch drivers Documentation samples sound tools/testing -type f \
        ! -name 'Kconfig*' ! -name 'Kbuild*' ! -name 'Makefile*' ! -name '*.h' \
        ! -path 'arch/x86/*' ! -path 'drivers/net/loopback.c' \
        ! -regex 'drivers/\(base\|char\|clocksource\|pci\|rtc\|tty\|virtio\)/.*' -delete && \
    XZ_OPT='-2 -T2' tar cJf /linux-source.tar.xz .
ENV ARCH=x86 CROSS_COMPILE=i686-linux-gnu-
RUN make KCONFIG_ALLCONFIG=linux.config allnoconfig && make -j2 bzImage

FROM scratch AS kernel
COPY --from=linux /linux/arch/x86/boot/bzImage /linux-source.tar.xz /

# v86 runs 32-bit x86 Linux. The website needs only the assets and the guest file system.
FROM $ALPINE
# Alpine keeps only the newest package revisions, so do not pin them. apk checks the package signatures.
RUN apk add --no-cache build-base cmake cpio git gzip linux-headers samurai tar
WORKDIR /assets
# busybox.net is often slow. Mirrors keep the same archives, and the script checks each digest.
COPY download.sh /
RUN sh /download.sh 34f9ea6ff8636f2c9241153b9114eefa9e65674a45318ae1ef95bb5f31c53bb2 busybox-1.38.0.tar.bz2 \
    https://sources.buildroot.net/busybox/busybox-1.38.0.tar.bz2 \
    https://distfiles.alpinelinux.org/distfiles/edge/busybox-1.38.0.tar.bz2 \
    https://busybox.net/downloads/busybox-1.38.0.tar.bz2
# Omit tc, which requires obsolete CBQ headers, and x86 assembly that cannot link into a static PIE.
RUN mkdir /busybox && tar xf busybox-1.38.0.tar.bz2 -C /busybox --strip-components=1 && \
    cd /busybox && make defconfig >/dev/null && \
    sed -i -E -e 's/# CONFIG_STATIC is not set/CONFIG_STATIC=y/' \
        -e 's/^(CONFIG_(TC|SHA1_HWACCEL|SHA256_HWACCEL))=y$/# \1 is not set/' .config && \
    make -j2 busybox && cp .config /assets/busybox.config && cp LICENSE /assets/busybox-LICENSE

ADD --checksum=sha256:5a917692a77f13b124fbad79099fa0f23537a005ac9ce2c91501ff7030c18f42 \
    https://registry.npmjs.org/v86/-/v86-0.5.530.tgz /v86.tgz
RUN tar xf /v86.tgz --strip-components=2 package/build/libv86.mjs package/build/v86.wasm package/build/v86-fallback.wasm && \
    tar xOf /v86.tgz package/LICENSE > v86-LICENSE
ADD --checksum=sha256:be2a564f95c110b381fde87ea17b24adb50a5cd4c279ecb7991dee7821041069 \
    https://raw.githubusercontent.com/copy/v86/02983caf881d0f6b45552d112bf71487185ec33f/LICENSE.MIT ./v86-MIT
ADD --checksum=sha256:73e3f359102e3a9982c35fce98eb7cd08f18303ac7f1ba6ebfbe6cdc1c244d98 \
    https://raw.githubusercontent.com/copy/v86/02983caf881d0f6b45552d112bf71487185ec33f/bios/seabios.bin ./
RUN sh /download.sh efa8d529442ad168056f94ac6666b1b3543c62ff7af6d9e020561f4d0e32f959 seabios-1.16.2.tar.gz \
    https://distfiles.alpinelinux.org/distfiles/v3.18/seabios-1.16.2.tar.gz \
    https://snapshot.debian.org/archive/debian/20230601T000000Z/pool/main/s/seabios/seabios_1.16.2.orig.tar.gz \
    https://www.seabios.org/downloads/seabios-1.16.2.tar.gz
ADD --checksum=sha256:0d44b573a25c196349fe026fa53f0bb5c5e48db1125cd019313afc96a43f49cf \
    https://raw.githubusercontent.com/copy/v86/02983caf881d0f6b45552d112bf71487185ec33f/bios/seabios.config ./
COPY --from=kernel / /assets/
RUN chmod 644 * && git config --system --add safe.directory /src
