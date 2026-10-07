#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#include <string.h>

#include <xdp/xsk.h>

#include <linux/if_link.h>   // For XDP_FLAGS_DRV_MODE, XDP_FLAGS_SKB_MODE, etc.
#include <linux/if_xdp.h>    // For XDP ring layouts, flags, structures
#include <net/if.h>          // For if_nametoindex

#define FRAME_SIZE 2048
#define NUM_FRAMES 4096
#define UMEM_SIZE (FRAME_SIZE * NUM_FRAMES)
#define RX_SIZE 2048
#define FILL_SIZE 2048

static volatile sig_atomic_t running = 1;

static void stop(int sig)
{
    (void)sig;
    running = 0;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <interface> <queue>\n", argv[0]);
        return 1;
    }

    const char *ifname = argv[1];
    uint32_t queue = atoi(argv[2]);

    signal(SIGINT, stop);
    signal(SIGTERM, stop);

    void *buffer = NULL;

    if (posix_memalign(&buffer, getpagesize(), UMEM_SIZE) != 0) {
        perror("posix_memalign");
        return 1;
    }

    memset(buffer, 0, UMEM_SIZE);

    struct xsk_umem *umem = NULL;
    struct xsk_ring_prod fill;
    struct xsk_ring_cons comp;

    struct xsk_umem_config umem_cfg = {
        .fill_size = FILL_SIZE,
        .comp_size = FILL_SIZE,
        .frame_size = FRAME_SIZE,
        .frame_headroom = 0,
        .flags = 0
    };

    int err = xsk_umem__create(
        &umem,
        buffer,
        UMEM_SIZE,
        &fill,
        &comp,
        &umem_cfg
    );

    if (err) {
        fprintf(stderr, "xsk_umem__create failed: %d\n", err);
        free(buffer);
        return 1;
    }

    struct xsk_ring_cons rx;

    struct xsk_socket_config xsk_cfg = {
        .rx_size = RX_SIZE,
        .tx_size = 0,
        .libbpf_flags = 0,
        .xdp_flags = XDP_FLAGS_DRV_MODE,
        .bind_flags = XDP_ZEROCOPY
    };

    struct xsk_socket *xsk = NULL;

    err = xsk_socket__create(
        &xsk,
        ifname,
        queue,
        umem,
        &rx,
        NULL,
        &xsk_cfg
    );

    if (err) {
        fprintf(stderr,
            "AF_XDP socket creation failed: %d\n"
            "The NIC/driver may not support zero-copy.\n",
            err);

        xsk_umem__delete(umem);
        free(buffer);
        return 1;
    }

    uint32_t idx;
    int ret = xsk_ring_prod__reserve(&fill, FILL_SIZE, &idx);

    if (ret != FILL_SIZE) {
        fprintf(stderr, "Unable to reserve FILL ring entries\n");
        xsk_socket__delete(xsk);
        xsk_umem__delete(umem);
        free(buffer);
        return 1;
    }

    for (int i = 0; i < FILL_SIZE; i++) {
        *xsk_ring_prod__fill_addr(&fill, idx++) =
        (uint64_t)i * FRAME_SIZE;
    }

    xsk_ring_prod__submit(&fill, FILL_SIZE);

    printf("AF_XDP zero-copy receiver started on %s queue %u\n",
        ifname, queue);

    unsigned long packets = 0;
    unsigned long next_report = 10000;

    while (running) {
        uint32_t rx_idx, fill_idx;
        unsigned int received =
        xsk_ring_cons__peek(&rx, 64, &rx_idx);

        if (!received) {
            usleep(1000);
            continue;
        }

        // Reserve space to hand the received frames back to the kernel
        while (xsk_ring_prod__reserve(&fill, received, &fill_idx) != received)
            ;

        for (unsigned int i = 0; i < received; i++) {
            const struct xdp_desc *desc =
            xsk_ring_cons__rx_desc(&rx, rx_idx + i);

            volatile unsigned char *packet =
            (unsigned char *)buffer + desc->addr;

            (void)packet;

            *xsk_ring_prod__fill_addr(&fill, fill_idx + i) = desc->addr;

            packets++;
        }

        xsk_ring_cons__release(&rx, received);
        xsk_ring_prod__submit(&fill, received);

        if (packets >= next_report) {
            printf("Received packets: %lu\n", packets);
            next_report += 10000;
        }
    }

    printf("Final packet count: %lu\n", packets);

    xsk_socket__delete(xsk);
    xsk_umem__delete(umem);
    free(buffer);

    return 0;
}
