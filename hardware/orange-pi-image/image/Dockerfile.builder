FROM orangepi:latest

# Orange Pi's A733 U-Boot branch includes a vendor DTC binary built for x86-64.
# The upstream container installs the matching cross-architecture libc but does
# not expose its loader at the path encoded in that binary.
RUN apt-get update \
    && apt-get install -y --no-install-recommends busybox \
    && rm -rf /var/lib/apt/lists/* \
    && mkdir -p /lib64 \
    && ln -s /usr/x86_64-linux-gnu/lib64/ld-linux-x86-64.so.2 /lib64/ld-linux-x86-64.so.2 \
    && ln -s /usr/x86_64-linux-gnu/lib /lib/x86_64-linux-gnu
