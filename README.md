# microstructure
A study on HFT stack. Feed handler, order book, matching engine, FIX gateway, risk from scratch.

## Dependencies

Install dpdk system wide!
```bash
git clone --depth 1 --branch v26.07 https://github.com/DPDK/dpdk.git
cd dpdk
meson setup build -Dbuildtype=release -Dplatform=native
sudo ninja -C build install
sudo ldconfig
```
