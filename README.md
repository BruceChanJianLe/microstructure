# microstructure
A study on HFT stack. Feed handler, order book, matching engine, FIX gateway, risk from scratch.

## Dependencies

You will need to have this build first to provide dpdk lib for the project.
```bash
git clone --depth 1 --branch v26.07 https://github.com/DPDK/dpdk.git
cd dpdk
meson setup build --prefix=$(pwd)/install -Dbuildtype=release -Dplatform=native
ninja -C build install
```

Use `HFT_DPDK_INSTALL_DIR` flag to point to another dpdk lib if you have.
