/*
 * Ring-3 UDP socket bridge: the single system socket table wired to the
 * kernel network path (real NIC frames, firewall, net_stack).
 *
 * Policy (documented in docs/ZEROOS_MASTER/NETWORKING.md):
 *  - Firewall stays in the packet path. Init installs the two default rules
 *    that make the socket API usable: UDP egress system-wide and UDP ingress
 *    (per-port ownership is then enforced by the owner-bound socket table).
 *    Additional rules can restrict either direction later.
 *  - Loopback (127.0.0.0/8, or the configured local address) is delivered
 *    directly between sockets in the same table after both firewall
 *    directions are evaluated, so local IPC works without a NIC.
 *  - External IPv4/UDP is transmitted through net_stack's firewall-checked
 *    builder onto the live netif/rtl8139 path once the next-hop MAC is
 *    resolved through the driver's ARP cache.
 *  - Unknown ports and foreign/stale handles are rejected; a full receive
 *    queue drops newest without blocking RX.
 */
#include "net_socket_bridge.h"
#include "syscall.h"
#include "net_stack.h"
#include "netif.h"
#include "random.h"
#include "kstring.h"
#ifndef ZEROOS_HOST_TEST
#include "sync.h"
#endif

/* Resolved at link time: implemented by kernel/net_nic.c in the kernel and
 * by a fake interface in tests/net_socket_bridge_test.c. */
struct netif *net_nic_interface(void);
int net_nic_route_mac(uint32_t destination_ipv4, uint8_t mac_out[6]);
int net_nic_attached(void);

#define BRIDGE_FAMILY_IPV4 4U
#define BRIDGE_EPHEMERAL_FIRST 49152U
#define BRIDGE_EPHEMERAL_COUNT 16384U
#define BRIDGE_LOOPBACK_ADDRESS 0x7f000001U
#define BRIDGE_DEFAULT_MTU 1500U

static struct net_udp_socket_table socket_table;
static struct net_stack network_stack;
static int bridge_initialized;
#ifndef ZEROOS_HOST_TEST
/* IRQ-saving spinlock, matching the kernel's shared-state convention: the
 * scheduler preempts on timer ticks, so a plain spinlock could be held by a
 * preempted task while another task spins on it. No IRQ handler takes this
 * lock, so disabling interrupts across it cannot invert against RX. */
static struct spinlock bridge_lock;
static uint64_t bridge_lock_acquire(void) {
    return spin_lock_irqsave(&bridge_lock);
}
static void bridge_lock_release(uint64_t flags) {
    spin_unlock_irqrestore(&bridge_lock, flags);
}
#else
/* Host tests run in Ring 3 where interrupt-flag manipulation is illegal;
 * the bridge is single-threaded there, so the lock is a no-op. */
static uint64_t bridge_lock_acquire(void) { return 0; }
static void bridge_lock_release(uint64_t flags) { (void)flags; }
#endif
static uint32_t bridge_local_ipv4;
static uint32_t bridge_ephemeral_next = BRIDGE_EPHEMERAL_FIRST;
static uint64_t bridge_loopback_datagrams;
static uint64_t bridge_external_datagrams;

struct netif *net_nic_interface(void); /* documented above */

static int address_is_loopback(uint32_t address) {
    return (address >> 24) == 127U;
}

static void bridge_set_ipv4_locked(uint32_t ipv4_address) {
    bridge_local_ipv4 = ipv4_address;
    if (ipv4_address)
        (void)net_stack_set_ipv4_address(&network_stack, ipv4_address);
}

static void bridge_install_default_policy(struct net_stack *stack) {
    struct zd_fw_rule outbound = {0};
    struct zd_fw_rule inbound = {0};

    outbound.dir = ZD_FW_OUT;
    outbound.proto = ZD_FW_UDP;
    outbound.action = ZD_FW_ALLOW;
    (void)net_fw_add(&stack->ipv4_firewall, &outbound, 0);
    inbound.dir = ZD_FW_IN;
    inbound.proto = ZD_FW_UDP;
    inbound.action = ZD_FW_ALLOW;
    (void)net_fw_add(&stack->ipv4_firewall, &inbound, 0);
}

int net_socket_bridge_init(void) {
    if (bridge_initialized)
        return 0;
#ifndef ZEROOS_HOST_TEST
    spinlock_init_rank(&bridge_lock,LOCK_RANK_DEVICE);
#endif
    net_udp_socket_table_init(&socket_table);
    net_stack_init(&network_stack, net_udp_socket_dispatch, &socket_table);
    bridge_install_default_policy(&network_stack);
    bridge_local_ipv4 = 0;
    bridge_initialized = 1;
    return 0;
}

void net_socket_bridge_set_ipv4(uint32_t ipv4_address) {
    uint64_t flags;

    if (!bridge_initialized)
        return;
    flags = bridge_lock_acquire();
    bridge_set_ipv4_locked(ipv4_address);
    bridge_lock_release(flags);
}

void net_socket_bridge_frame(const uint8_t *frame, uint16_t length) {
    struct netif *interface;
    uint64_t flags;

    if (!bridge_initialized || !frame || length < 14U)
        return;
    interface = net_nic_interface();
    if (!interface)
        return;
    flags = bridge_lock_acquire();
    if (network_stack.ipv4_configured &&
        bridge_local_ipv4 != network_stack.ipv4_local_address)
        bridge_set_ipv4_locked(bridge_local_ipv4);
    (void)net_stack_input(&network_stack, interface, frame, length);
    bridge_lock_release(flags);
}

int net_socket_bridge_bind(uint32_t owner, uint16_t local_port,
                           uint64_t *handle_out) {
    uint64_t flags;
    int result;
    int attempts;

    if (!bridge_initialized || !owner || !handle_out)
        return -ZEROOS_EINVAL;
    flags = bridge_lock_acquire();
    if (local_port != 0) {
        result = net_udp_socket_bind(&socket_table, owner, 0, local_port,
                                     handle_out);
        bridge_lock_release(flags);
        if (result == 0)
            return 0;
        if (result == -3)
            return -ZEROOS_EADDRINUSE;
        if (result == -4)
            return -ZEROOS_ENOBUFS;
        return -ZEROOS_EINVAL;
    }
    /* Ephemeral allocation: random candidate over the IANA dynamic range,
     * bounded probe of the table, sequentially advanced on collision. */
    result = -4;
    for (attempts = 0; attempts < (int)BRIDGE_EPHEMERAL_COUNT; ++attempts) {
        /* Ephemeral-port hints come from the kernel fast PRNG (Section O):
         * kernel jitter must not consume the Ring-3 cryptographic stream. */
        uint32_t r = fast_random_ready() ? (uint32_t)fast_random_u64() : 0U;
        uint16_t candidate;

        if (r == 0) {
            candidate = (uint16_t)(BRIDGE_EPHEMERAL_FIRST +
                                   (bridge_ephemeral_next -
                                    BRIDGE_EPHEMERAL_FIRST) %
                                       BRIDGE_EPHEMERAL_COUNT);
            bridge_ephemeral_next++;
        } else {
            candidate = (uint16_t)(BRIDGE_EPHEMERAL_FIRST +
                                   (r % BRIDGE_EPHEMERAL_COUNT));
        }
        result = net_udp_socket_bind(&socket_table, owner, 0, candidate,
                                     handle_out);
        if (result == 0)
            break;
        if (result != -3) {
            bridge_lock_release(flags);
            return -ZEROOS_EINVAL;
        }
    }
    bridge_lock_release(flags);
    if (result == 0)
        return 0;
    return result == -4 ? -ZEROOS_ENOBUFS : -ZEROOS_EADDRINUSE;
}

static int bridge_send_locked(uint32_t owner, uint64_t handle,
                              uint32_t destination_ipv4,
                              uint16_t destination_port,
                              const uint8_t *payload, uint16_t length,
                              uint16_t source_port) {
    struct netif *interface;

    (void)owner;
    (void)handle;
    uint8_t next_hop_mac[6];

    /* Loopback: deliver straight into the socket table after both firewall
     * directions admit the flow. This path needs no NIC and no lease. */
    if (address_is_loopback(destination_ipv4) ||
        (bridge_local_ipv4 && destination_ipv4 == bridge_local_ipv4)) {
        uint8_t source[16] = {0}, destination[16] = {0};
        uint32_t local = bridge_local_ipv4 ? bridge_local_ipv4
                                           : BRIDGE_LOOPBACK_ADDRESS;
        struct zd_fw_flow out_flow = {
            .dir = ZD_FW_OUT, .proto = ZD_FW_UDP,
            .src_ip = local, .dst_ip = destination_ipv4,
            .src_port = source_port, .dst_port = destination_port,
            .conn_known = 0, .app_id = ""
        };
        struct zd_fw_flow in_flow = {
            .dir = ZD_FW_IN, .proto = ZD_FW_UDP,
            .src_ip = local, .dst_ip = destination_ipv4,
            .src_port = source_port, .dst_port = destination_port,
            .conn_known = 0, .app_id = ""
        };
        if (net_fw_decide(&network_stack.ipv4_firewall, &out_flow) !=
                ZD_FW_ALLOW ||
            net_fw_decide(&network_stack.ipv4_firewall, &in_flow) !=
                ZD_FW_ALLOW)
            return -ZEROOS_EACCES;
        source[10] = source[11] = 0xff;
        destination[10] = destination[11] = 0xff;
        source[12] = (uint8_t)(local >> 24);
        source[13] = (uint8_t)(local >> 16);
        source[14] = (uint8_t)(local >> 8);
        source[15] = (uint8_t)local;
        destination[12] = (uint8_t)(destination_ipv4 >> 24);
        destination[13] = (uint8_t)(destination_ipv4 >> 16);
        destination[14] = (uint8_t)(destination_ipv4 >> 8);
        destination[15] = (uint8_t)destination_ipv4;
        if (net_udp_socket_dispatch(&socket_table, BRIDGE_FAMILY_IPV4, 1U,
                                    source, destination, source_port,
                                    destination_port, payload, length) != 0)
            return -ZEROOS_EMSGSIZE;
        bridge_loopback_datagrams++;
        return 0;
    }

    if (!net_nic_attached() || !bridge_local_ipv4)
        return -ZEROOS_ENETUNREACH;
    interface = net_nic_interface();
    if (!interface)
        return -ZEROOS_ENODEV;
    if (!network_stack.ipv4_configured ||
        network_stack.ipv4_local_address != bridge_local_ipv4)
        bridge_set_ipv4_locked(bridge_local_ipv4);
    if (net_nic_route_mac(destination_ipv4, next_hop_mac) != 0)
        return -ZEROOS_EAGAIN;
    {
        int rc = net_stack_send_udp_ipv4(&network_stack, interface,
                                         next_hop_mac, destination_ipv4,
                                         source_port, destination_port,
                                         payload, length);
        if (rc == -3)
            return -ZEROOS_EACCES;
        if (rc == -2)
            return -ZEROOS_EMSGSIZE; /* Section N: exceeds the interface MTU. */
        if (rc != 0)
            return -ZEROOS_EIO;
    }
    bridge_external_datagrams++;
    return 0;
}

int net_socket_bridge_send(uint32_t owner, uint64_t handle,
                           uint32_t destination_ipv4,
                           uint16_t destination_port,
                           const uint8_t *payload, uint16_t length) {
    uint64_t flags;
    uint16_t source_port = 0;
    int result;

    if (!bridge_initialized || !owner || !destination_port ||
        destination_ipv4 == 0 || destination_ipv4 == 0xffffffffU ||
        (length && !payload) || length > NET_UDP_SOCKET_PAYLOAD_MAX)
        return -ZEROOS_EINVAL;
    flags = bridge_lock_acquire();
    if (net_udp_socket_lookup_port(&socket_table, owner, handle,
                                   &source_port) != 0 || !source_port) {
        bridge_lock_release(flags);
        return -ZEROOS_EBADF;
    }
    result = bridge_send_locked(owner, handle, destination_ipv4,
                                destination_port, payload, length,
                                source_port);
    bridge_lock_release(flags);
    if (result == 0)
        return (int)length;
    return result;
}

int net_socket_bridge_receive(uint32_t owner, uint64_t handle,
                              uint8_t *buffer, uint16_t capacity,
                              struct net_udp_receive_info *info) {
    uint64_t flags;
    struct net_udp_receive_info local_info;
    int result;

    if (!bridge_initialized || !owner || !buffer || !capacity || !info)
        return -ZEROOS_EINVAL;
    flags = bridge_lock_acquire();
    result = net_udp_socket_receive(&socket_table, owner, handle, buffer,
                                    capacity, &local_info);
    bridge_lock_release(flags);
    if (result == 0) {
        *info = local_info;
        return (int)local_info.length;
    }
    if (result == 1)
        return -ZEROOS_EAGAIN;
    if (result == -2)
        return -ZEROOS_EMSGSIZE;
    return -ZEROOS_EBADF;
}

int net_socket_bridge_close(uint32_t owner, uint64_t handle) {
    uint64_t flags;
    int result;

    if (!bridge_initialized || !owner || !handle)
        return -ZEROOS_EINVAL;
    flags = bridge_lock_acquire();
    result = net_udp_socket_close(&socket_table, owner, handle);
    bridge_lock_release(flags);
    return result == 0 ? 0 : -ZEROOS_EBADF;
}

int net_socket_bridge_close_owner(uint32_t owner) {
    uint64_t flags;
    int closed;

    if (!bridge_initialized || !owner)
        return 0;
    flags = bridge_lock_acquire();
    closed = net_udp_socket_close_owner(&socket_table, owner);
    bridge_lock_release(flags);
    return closed;
}

struct zd_fw *net_socket_bridge_firewall(void) {
    return bridge_initialized ? &network_stack.ipv4_firewall : 0;
}

int net_socket_bridge_debug_validate(void) {
    uint8_t junk[8];
    struct net_udp_receive_info info;
    uint64_t handle = 0;

    if (!bridge_initialized)
        return -1;
    /* A bound socket with no datagrams must report empty, not success. */
    if (net_socket_bridge_bind(1U, 0, &handle) != 0 || handle == 0)
        return -1;
    if (net_socket_bridge_receive(2U, handle, junk, sizeof(junk), &info) !=
        -ZEROOS_EBADF)
        return -1;
    if (net_socket_bridge_receive(1U, handle, junk, sizeof(junk), &info) !=
        -ZEROOS_EAGAIN)
        return -1;
    if (net_socket_bridge_close(1U, handle) != 0)
        return -1;
    if (net_socket_bridge_close(1U, handle) != -ZEROOS_EBADF)
        return -1;
    return 0;
}
