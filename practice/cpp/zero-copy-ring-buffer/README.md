```bash
sudo apt install libbpf-dev libxdp-dev pkg-config
```
## Create the XDP Redirect Program

```c
#include <linux/bpf.h>
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_endian.h>

struct {
    __uint(type, BPF_MAP_TYPE_XSKMAP);
    __uint(max_entries, 64);
    __type(key, __u32);
    __type(value, __u32);
} xsks_map SEC(".maps");

SEC("xdp")
int xdp_redirect_to_xsk(struct xdp_md *ctx)
{
    __u32 queue = ctx->rx_queue_index;

    return bpf_redirect_map(&xsks_map, queue, XDP_PASS);
}

char LICENSE[] SEC("license") = "GPL";
```

The XDP program executes extremely early in packet reception. It obtains the
incoming queue number and attempts to redirect the packet through the XSKMAP.

Linux specifically uses BPF_MAP_TYPE_XSKMAP with bpf_redirect_map() to connect
an XDP program to an AF_XDP socket. (Kernel.org)

If the queue does not have an AF_XDP socket registered, XDP_PASS allows normal
processing instead.

Time to compile it:  
```bash
clang -O2 -g -target bpf -idirafter /usr/include -idirafter /usr/include/x86_64-linux-gnu -c xdp_redirect.c -o xdp_redirect.o
```

Why the `-idirafter` flag?
- **Acts as a Safe Fallback**: The kernel strips away standard system headers using `-nostdinc`. It uses `-idirafter` to point to the compiler's internal directory (for basics like `<stdarg.h>`), ensuring they are only used as a last resort.
- **Prevents Header Pollution**: Because `-idirafter` places directories at the absolute end of the search path, it guarantees that the kernel's own internal definitions are always checked first and never overridden by toolchain/user-space files.
- **Avoids Compilation Crashes**: Mixing user-space and kernel-space headers causes severe type conflicts. Pushing toolchain paths to the back eliminates the risk of accidentally injecting conflicting definitions.
- **Safely Bridges User/Kernel Headers**: For drivers that share API files with user applications, it allows those shared directories to be appended safely without overriding core kernel code.

## Create Userspace Receiver

```bash
gcc -O2 -Wall -Wextra receiver.c -o receiver $(pkg-config --cflags --libs libxdp libbpf)
```
