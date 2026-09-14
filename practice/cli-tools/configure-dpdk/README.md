> Installing and Configuring DPDK

## Building & Installing DPDK

```bash
git clone https://github.com/dpdk/dpdk.git
cd dpdk
git tag --sort=-version:refname | head
# v26.07 is the latest one as of the time of writing
```

Note that you should not use the rc tags as they as for release candidate.  

```bash
sudo apt install -y build-essential meson ninja-build python3-pyelftools libnuma-dev
meson setup -Dexamples=all build

# Audit the build configuration
meson configure build
```

Install dpdk:  
```bash
sudo meson install -C build
sudo ldconfig
```

Seems like meson install will do the ldconfig setup to linking the libraries,
but oh well, let's be safe.  

## Analysis the Available Hardware

Noted that note all NIC works with DPDK, generally, Wi-Fi card is not supported
so you want to check before doing it.  
