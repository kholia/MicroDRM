FROM debian:bookworm-slim AS toolchain

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        ca-certificates curl gcc libc6-dev make python3 unzip xz-utils \
    && rm -rf /var/lib/apt/lists/*

RUN curl -fsSL --retry 3 \
        https://ww1.microchip.com/downloads/aemDocuments/documents/DEV/ProductDocuments/SoftwareTools/xc-dsc-v4.00-full-install-linux64.tar.xz \
        -o /tmp/xc-dsc.tar.xz \
    && curl -fsSL --retry 3 \
        https://packs.download.microchip.com/Microchip.dsPIC33AK-MP_DFP.1.3.185.atpack \
        -o /tmp/dsPIC33AK-MP.atpack \
    && printf '%s\n' \
        '4fa70007bf28e246c39ec280270f510a8e003993671297c412ccf8e57c8eacef  /tmp/xc-dsc.tar.xz' \
        '4f114be0ce244aae1346288ef6480764a895753f9e6fa459afaa5dac996b8f1b  /tmp/dsPIC33AK-MP.atpack' \
        | sha256sum --check \
    && tar -xJf /tmp/xc-dsc.tar.xz -C /opt \
    && unzip -q /tmp/dsPIC33AK-MP.atpack 'xc16/*' -d /opt/dsPIC33AK-MP \
    && rm /tmp/xc-dsc.tar.xz /tmp/dsPIC33AK-MP.atpack \
    && /opt/xc-dsc-v4.00/bin/xc-dsc-gcc --version

ENV PATH="/opt/xc-dsc-v4.00/bin:${PATH}" \
    DFP="/opt/dsPIC33AK-MP/xc16"

WORKDIR /src

FROM toolchain AS build
COPY Makefile firmware.c ddc.c ddc.h test_ddc.c capture.py ./
RUN make all check

FROM scratch AS artifacts
COPY --from=build /src/build/donglesdr.hex /src/build/donglesdr.elf /src/build/donglesdr.map /
