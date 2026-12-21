/* Colibri OS -- network: card drivers and a small TCP/IP stack (IPv4).

   No interrupts: the card is asked ("polled"). net_service() runs from the
   desktop loop and while a program waits for the network.

   Parts, bottom to top:
     card driver    Intel e1000 / e1000e family, Realtek RTL8111/8168/8125
     Ethernet + ARP who has which IP address in the local network
     IPv4 + ICMP    packets to other computers, ping
     UDP: DHCP, DNS get an address from the router, turn names into addresses
     TCP            reliable connections (web pages, ...)                     */
#include "kernel.h"

#define ETH_MTU   1500
#define FRAME_MAX 1536

static void put16(u8 *p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static void put32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

/* ========================================================================
   Card drivers
   ======================================================================== */
typedef struct {
    char name[42];
    u8 mac[6];
    int (*send)(const void *frame, int len);
    int (*recv)(u8 *out);                   /* one frame (length) or 0 */
    int (*link)(void);                      /* cable in and connected? */
} Nic;
static Nic nic;
static int have_nic;
static int nic_is_wifi;                     /* the card in use is the WiFi (net_use_wifi) */
static u64 rx_count, tx_count, rx_bytes, tx_bytes;

#define R32(base, off) (*(volatile u32 *)((base) + (off)))
#define R16(base, off) (*(volatile u16 *)((base) + (off)))
#define R8(base, off)  (*(volatile u8 *)((base) + (off)))

/* --- Intel e1000 / e1000e (82540, 82545, 82574, I217/I218/I219) ------------ */
#define E_RING 64
typedef struct { u64 addr; u16 len, csum; u8 status, errors; u16 special; } ERxDesc;
typedef struct { u64 addr; u16 len; u8 cso, cmd, status, css; u16 special; } ETxDesc;
static u64 e_base;
static ERxDesc *e_rx;
static ETxDesc *e_tx;
static u8 *e_rxbuf, *e_txbuf;
static int e_rx_next, e_tx_next;

static int e1000_send(const void *frame, int len) {
    ETxDesc *d = &e_tx[e_tx_next];
    if (d->cmd && !(d->status & 1)) return 0;          /* ring full */
    memcpy(e_txbuf + e_tx_next * 2048, frame, len);
    d->len = (u16)len;
    d->status = 0;
    d->cmd = 1 | 2 | 8;                                /* end of packet, add CRC, report */
    e_tx_next = (e_tx_next + 1) % E_RING;
    __asm__ volatile("sfence" ::: "memory");
    R32(e_base, 0x3818) = e_tx_next;                   /* TDT */
    return 1;
}
static int e1000_recv(u8 *out) {
    ERxDesc *d = &e_rx[e_rx_next];
    int len;
    if (!(d->status & 1)) return 0;                    /* nothing new */
    len = d->len;
    if (!(d->status & 2) || d->errors || len > FRAME_MAX) len = -1;   /* broken or split: skip */
    else memcpy(out, e_rxbuf + e_rx_next * 2048, len);
    d->status = 0;
    R32(e_base, 0x2818) = e_rx_next;                   /* RDT: give it back */
    e_rx_next = (e_rx_next + 1) % E_RING;
    return len < 0 ? -1 : len;
}
static int e1000_link(void) { return (R32(e_base, 0x0008) & 2) != 0; }

static int e1000_start(int bus, int dev, int fn, u32 did) {
    u32 ral, rah;
    int i;
    e_base = pci_bar(bus, dev, fn, 0);
    if (!e_base) return 0;
    map_range(e_base, 0x20000, 2);
    pci_write(bus, dev, fn, PCI_COMMAND, pci_read(bus, dev, fn, PCI_COMMAND) | PCI_CMD_DMA | PCI_CMD_NO_INTX);   /* memory + bus master, no INTx */
    R32(e_base, 0x00D8) = 0xFFFFFFFF;                  /* IMC: no interrupts */
    R32(e_base, 0x0000) |= 1u << 26;                   /* CTRL.RST */
    for (i = 0; i < 100 && (R32(e_base, 0x0000) & (1u << 26)); i++) delay_ms(1);
    delay_ms(10);
    R32(e_base, 0x00D8) = 0xFFFFFFFF;
    R32(e_base, 0x0000) = (R32(e_base, 0x0000) | (1 << 6) | (1 << 5)) & ~((1u << 31) | (1 << 3));  /* link up, auto speed */
    ral = R32(e_base, 0x5400); rah = R32(e_base, 0x5404);
    if (!ral && !(rah & 0xFFFF)) {                     /* firmware left no address: read the EEPROM */
        for (i = 0; i < 3; i++) {
            u32 v = 0;
            int w;
            R32(e_base, 0x0014) = 1 | ((u32)i << 8);
            for (w = 0; w < 100000 && !((v = R32(e_base, 0x0014)) & 0x10); w++) __asm__ volatile("pause");
            nic.mac[i * 2] = (u8)(v >> 16); nic.mac[i * 2 + 1] = (u8)(v >> 24);
        }
        R32(e_base, 0x5400) = nic.mac[0] | nic.mac[1] << 8 | nic.mac[2] << 16 | (u32)nic.mac[3] << 24;
        R32(e_base, 0x5404) = nic.mac[4] | nic.mac[5] << 8 | (1u << 31);
    } else {
        for (i = 0; i < 4; i++) nic.mac[i] = (u8)(ral >> (i * 8));
        nic.mac[4] = (u8)rah; nic.mac[5] = (u8)(rah >> 8);
    }
    for (i = 0; i < 128; i++) R32(e_base, 0x5200 + i * 4) = 0;   /* multicast table */

    e_rx = (ERxDesc *)pages_alloc(1); memset(e_rx, 0, 4096);
    e_tx = (ETxDesc *)pages_alloc(1); memset(e_tx, 0, 4096);
    e_rxbuf = (u8 *)pages_alloc(E_RING * 2048 / 4096);
    e_txbuf = (u8 *)pages_alloc(E_RING * 2048 / 4096);
    for (i = 0; i < E_RING; i++) { e_rx[i].addr = (u64)(e_rxbuf + i * 2048); e_tx[i].addr = (u64)(e_txbuf + i * 2048); }
    R32(e_base, 0x2800) = (u32)(u64)e_rx; R32(e_base, 0x2804) = (u32)((u64)e_rx >> 32);
    R32(e_base, 0x2808) = E_RING * 16;
    R32(e_base, 0x2810) = 0; R32(e_base, 0x2818) = E_RING - 1;
    R32(e_base, 0x0100) = (1 << 1) | (1 << 15) | (1 << 26);     /* RCTL: on, broadcast, strip CRC, 2 KB */
    R32(e_base, 0x3800) = (u32)(u64)e_tx; R32(e_base, 0x3804) = (u32)((u64)e_tx >> 32);
    R32(e_base, 0x3808) = E_RING * 16;
    R32(e_base, 0x3810) = 0; R32(e_base, 0x3818) = 0;
    R32(e_base, 0x0410) = 0x0060200A;                           /* TIPG */
    R32(e_base, 0x0400) = (1 << 1) | (1 << 3) | (0x0F << 4) | (0x40 << 12);   /* TCTL: on, pad */
    e_rx_next = e_tx_next = 0;
    format(nic.name, sizeof(nic.name), "Intel Ethernet (%04x)", did);
    nic.send = e1000_send; nic.recv = e1000_recv; nic.link = e1000_link;
    return 1;
}

static int e1000_supported(u32 did) {
    static const u16 ids[] = {
        0x100E, 0x100F, 0x1004, 0x100C, 0x1015, 0x1019, 0x101E, 0x1026, 0x1075, 0x1076, 0x107C,  /* 8254x */
        0x10D3, 0x10F6, 0x150C,                                          /* 82574 / 82583 */
        0x153A, 0x153B, 0x155A, 0x1559, 0x15A0, 0x15A1, 0x15A2, 0x15A3,  /* I217 / I218 */
        0x156F, 0x1570, 0x15B7, 0x15B8, 0x15B9, 0x15BB, 0x15BC, 0x15BD, 0x15BE,   /* I219 */
        0x15D6, 0x15D7, 0x15D8, 0x15E3, 0x15F9, 0x15FA, 0x15FB, 0x15FC, 0x0D4C, 0x0D4D, 0x0D4E,
        0x0D4F, 0x0D53, 0x0D55, 0x1A1C, 0x1A1D, 0x1A1E, 0x1A1F, 0x0DC5, 0x0DC6, 0x0DC7, 0x0DC8,
        0x550A, 0x550B, 0x550C, 0x550D, 0x550E, 0x550F, 0x5510, 0x5511, 0 };
    for (int i = 0; ids[i]; i++) if (ids[i] == did) return 1;
    return 0;
}

/* --- Realtek RTL8111 / 8168 / 8125 (most mainboards) ---------------------- */
#define RT_RING 64
typedef struct { u32 opts1, opts2; u64 addr; } RtDesc;
static u64 rt_base;
static RtDesc *rt_rx, *rt_tx;
static u8 *rt_rxbuf, *rt_txbuf;
static int rt_rx_next, rt_tx_next, rt_8125;

static int rtl_send(const void *frame, int len) {
    RtDesc *d = &rt_tx[rt_tx_next];
    if (d->opts1 & (1u << 31)) return 0;               /* still the card's */
    if (len < 60) { memset(rt_txbuf + rt_tx_next * 2048 + len, 0, 60 - len); }
    memcpy(rt_txbuf + rt_tx_next * 2048, frame, len);
    if (len < 60) len = 60;
    d->opts2 = 0;
    __asm__ volatile("sfence" ::: "memory");
    d->opts1 = (1u << 31) | (1u << 29) | (1u << 28) | (rt_tx_next == RT_RING - 1 ? 1u << 30 : 0) | (u32)len;
    rt_tx_next = (rt_tx_next + 1) % RT_RING;
    __asm__ volatile("sfence" ::: "memory");
    if (rt_8125) R16(rt_base, 0x90) = 1;               /* TxPoll (8125) */
    else R8(rt_base, 0x38) = 0x40;                     /* TxPoll: normal queue */
    return 1;
}
static int rtl_recv(u8 *out) {
    RtDesc *d = &rt_rx[rt_rx_next];
    u32 o = d->opts1;
    int len;
    if (o & (1u << 31)) return 0;                      /* card still owns it */
    len = (int)(o & 0x3FFF) - 4;                       /* without the CRC */
    if ((o & (3u << 28)) != (3u << 28) || (o & (1u << 21)) || len <= 0 || len > FRAME_MAX) len = -1;
    else memcpy(out, rt_rxbuf + rt_rx_next * 2048, len);
    d->opts2 = 0;
    __asm__ volatile("sfence" ::: "memory");
    d->opts1 = (1u << 31) | (rt_rx_next == RT_RING - 1 ? 1u << 30 : 0) | 2048;
    rt_rx_next = (rt_rx_next + 1) % RT_RING;
    return len;
}
static int rtl_link(void) { return (R8(rt_base, 0x6C) & 2) != 0; }

static int rtl_start(int bus, int dev, int fn, u32 did) {
    int i;
    u32 ver;
    rt_base = pci_bar(bus, dev, fn, 2);                /* 8168/8125: registers in BAR 2 */
    if (!rt_base) rt_base = pci_bar(bus, dev, fn, 1);
    if (!rt_base) return 0;
    map_range(rt_base, 0x10000, 2);
    pci_write(bus, dev, fn, PCI_COMMAND, pci_read(bus, dev, fn, PCI_COMMAND) | PCI_CMD_DMA | PCI_CMD_NO_INTX);
    rt_8125 = did == 0x8125 || did == 0x8126 || did == 0x3000 || did == 0x5000;
    ver = R32(rt_base, 0x40) & 0x7CF00000;             /* chip version bits of TxConfig */
    if (rt_8125) R32(rt_base, 0x38) = 0; else R16(rt_base, 0x3C) = 0;   /* no interrupts */
    R8(rt_base, 0x37) = 0x10;                          /* reset */
    for (i = 0; i < 100 && (R8(rt_base, 0x37) & 0x10); i++) delay_ms(1);
    for (i = 0; i < 6; i++) nic.mac[i] = R8(rt_base, i);
    R8(rt_base, 0x50) = 0xC0;                          /* unlock config registers */
    rt_rx = (RtDesc *)pages_alloc(1); memset(rt_rx, 0, 4096);
    rt_tx = (RtDesc *)pages_alloc(1); memset(rt_tx, 0, 4096);
    rt_rxbuf = (u8 *)pages_alloc(RT_RING * 2048 / 4096);
    rt_txbuf = (u8 *)pages_alloc(RT_RING * 2048 / 4096);
    for (i = 0; i < RT_RING; i++) {
        rt_rx[i].addr = (u64)(rt_rxbuf + i * 2048);
        rt_rx[i].opts1 = (1u << 31) | (i == RT_RING - 1 ? 1u << 30 : 0) | 2048;
        rt_tx[i].addr = (u64)(rt_txbuf + i * 2048);
    }
    R16(rt_base, 0xDA) = 2048;                         /* biggest packet we take */
    R8(rt_base, 0xEC) = 0x3F;                          /* biggest packet we send (x128) */
    R16(rt_base, 0xE0) = (R16(rt_base, 0xE0) & ~0x0060) | 0x0008;   /* C+ mode: PCI DAC... keep it simple */
    R32(rt_base, 0x20) = (u32)(u64)rt_tx; R32(rt_base, 0x24) = (u32)((u64)rt_tx >> 32);
    R32(rt_base, 0xE4) = (u32)(u64)rt_rx; R32(rt_base, 0xE8) = (u32)((u64)rt_rx >> 32);
    R8(rt_base, 0x37) = 0x0C;                          /* receive + send on */
    R32(rt_base, 0x40) = (7u << 8) | (3u << 24);       /* TxConfig: DMA burst, gap */
    if (rt_8125) R32(rt_base, 0x44) = (8u << 27) | (7u << 8) | 0x0E;           /* RxConfig 8125 */
    else R32(rt_base, 0x44) = (1u << 15) | (1u << 14) | (7u << 8) | (1u << 11) | 0x0E;
    R32(rt_base, 0x08) = 0xFFFFFFFF; R32(rt_base, 0x0C) = 0xFFFFFFFF;   /* all multicast (harmless) */
    R8(rt_base, 0x50) = 0x00;                          /* lock again */
    rt_rx_next = rt_tx_next = 0;
    format(nic.name, sizeof(nic.name), "Realtek RTL%04x", did == 0x8168 ? 0x8111 : did);
    nic.send = rtl_send; nic.recv = rtl_recv; nic.link = rtl_link;
    klog("Net: Realtek chip version %08x", ver);
    return 1;
}
static int rtl_supported(u32 did) {
    return did == 0x8168 || did == 0x8161 || did == 0x8169 || did == 0x8125 || did == 0x8126 ||
           did == 0x3000 || did == 0x5000 || did == 0x2502 || did == 0x2600;
}

/* ========================================================================
   The stack
   ======================================================================== */
enum { NET_NONE, NET_NOLINK, NET_DHCP, NET_UP };
static int net_state;
static u32 my_ip, my_mask, my_gw, my_dns;
static u64 dbg_dns_out, dbg_dns_in, dbg_ip_in, dbg_ip_mine, dbg_arp_in, dbg_icmp_in, dbg_tcp_in;
static u8 frame_in[FRAME_MAX + 64];
static u8 frame_out[FRAME_MAX + 64];
static const u8 BCAST[6] = { 255, 255, 255, 255, 255, 255 };

static u16 csum_add(u32 sum, const u8 *p, int len) {
    while (len > 1) { sum += (u32)(p[0] << 8 | p[1]); p += 2; len -= 2; }
    if (len) sum += (u32)(p[0] << 8);
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (u16)sum;
}
static u16 csum(const u8 *p, int len) { return (u16)~csum_add(0, p, len); }
/* TCP/UDP checksum over the pseudo header + segment */
static u16 csum_l4(u32 src, u32 dst, int proto, const u8 *p, int len) {
    u32 s = (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) + (u32)proto + (u32)len;
    return (u16)~csum_add(s, p, len);
}

static void eth_send(const u8 *dst_mac, u16 type, u8 *frame, int payload) {
    memcpy(frame, dst_mac, 6);
    memcpy(frame + 6, nic.mac, 6);
    put16(frame + 12, type);
    if (nic.send(frame, 14 + payload)) { tx_count++; tx_bytes += 14 + (u64)payload; }
}

/* --- ARP ----------------------------------------------------------------- */
typedef struct { u32 ip; u8 mac[6]; u64 when; } ArpEntry;
static ArpEntry arp_tab[16];
typedef struct { u32 hop; int len; u64 when; u8 data[FRAME_MAX]; } Waiting;   /* packets waiting for an answer */
static Waiting *waiting;
#define WAITING 8
static u64 arp_asked[16]; static u32 arp_asked_ip[16];

static ArpEntry *arp_find(u32 ip) {
    for (int i = 0; i < 16; i++) if (arp_tab[i].when && arp_tab[i].ip == ip) return &arp_tab[i];
    return 0;
}
static void arp_learn(u32 ip, const u8 *mac) {
    ArpEntry *e = arp_find(ip);
    int i;
    if (!e) { e = &arp_tab[0]; for (i = 1; i < 16; i++) if (arp_tab[i].when < e->when) e = &arp_tab[i]; }
    e->ip = ip; memcpy(e->mac, mac, 6); e->when = ticks;
    for (i = 0; i < WAITING; i++)                      /* send what waited for this address */
        if (waiting[i].len && waiting[i].hop == ip) {
            memcpy(waiting[i].data, mac, 6);
            if (nic.send(waiting[i].data, waiting[i].len)) { tx_count++; tx_bytes += (u64)waiting[i].len; }
            waiting[i].len = 0;
        }
}
static void arp_send(int op, const u8 *mac, u32 ip) {
    u8 *a = frame_out + 14;
    put16(a, 1); put16(a + 2, 0x0800); a[4] = 6; a[5] = 4; put16(a + 6, (u16)op);
    memcpy(a + 8, nic.mac, 6); put32(a + 14, my_ip);
    memcpy(a + 18, op == 1 ? (const u8 *)"\0\0\0\0\0\0" : mac, 6); put32(a + 24, ip);
    eth_send(op == 1 ? BCAST : mac, 0x0806, frame_out, 28);
}
static void arp_ask(u32 ip) {
    int slot = ip & 15;
    if (arp_asked_ip[slot] == ip && ticks - arp_asked[slot] < 300) return;
    arp_asked_ip[slot] = ip; arp_asked[slot] = ticks;
    arp_send(1, 0, ip);
}
static void arp_in(const u8 *a, int len) {
    u32 sip, tip;
    dbg_arp_in++;
    if (len < 28 || c_be16(a) != 1 || c_be16(a + 2) != 0x0800) return;
    sip = c_be32(a + 14); tip = c_be32(a + 24);
    if (sip) arp_learn(sip, a + 8);
    if (c_be16(a + 6) == 1 && my_ip && tip == my_ip) arp_send(2, a + 8, sip);
}

/* --- IPv4 ------------------------------------------------------------------ */
static u16 ip_id;
/* payload already at frame_out + 34; returns 1 = sent or queued */
static u8 ip_ttl = 64;                      /* for the next packet only (traceroute) */
static int ip_send(u32 dst, int proto, int len) {
    u8 *h = frame_out + 14;
    u32 hop;
    ArpEntry *e;
    h[0] = 0x45; h[1] = 0; put16(h + 2, (u16)(20 + len)); put16(h + 4, ip_id++);
    put16(h + 6, 0x4000); h[8] = ip_ttl; h[9] = (u8)proto; put16(h + 10, 0);
    ip_ttl = 64;
    put32(h + 12, my_ip); put32(h + 16, dst);
    put16(h + 10, csum(h, 20));
    if (dst == 0xFFFFFFFF) { eth_send(BCAST, 0x0800, frame_out, 20 + len); return 1; }
    hop = (my_mask && (dst & my_mask) == (my_ip & my_mask)) ? dst : my_gw;
    if (!hop) return 0;
    e = arp_find(hop);
    if (e) { eth_send(e->mac, 0x0800, frame_out, 20 + len); return 1; }
    for (int i = 0; i < WAITING; i++)                  /* park it until the answer comes */
        if (!waiting[i].len || ticks - waiting[i].when > 2000) {
            memcpy(frame_out + 6, nic.mac, 6); put16(frame_out + 12, 0x0800);
            memcpy(waiting[i].data, frame_out, 34 + len);
            waiting[i].len = 34 + len; waiting[i].hop = hop; waiting[i].when = ticks;
            break;
        }
    arp_ask(hop);
    return 1;
}

/* --- Ping (ICMP echo) ---------------------------------------------------- */
static struct { u16 seq; u32 ip, from; int kind; u64 sent, got; } pings[16];
static u16 ping_seq;
static void icmp_in(u32 src, u8 *p, int len) {
    if (len < 8) return;
    if ((p[0] == 11 || p[0] == 3) && len >= 8 + 20 + 8) {     /* a router on the way: TTL ran out / cannot reach */
        u8 *in = p + 8, *ic;
        int ohl = (in[0] & 15) * 4;
        if (ohl < 20 || len < 8 + ohl + 8 || in[9] != 1) return;
        ic = in + ohl;                                          /* the start of our own ping, sent back */
        if (ic[0] == 8 && c_be16(ic + 4) == 0xC01B) {
            u16 seq = c_be16(ic + 6);
            int i = seq & 15;
            if (pings[i].seq == seq && !pings[i].got) { pings[i].got = ticks; pings[i].from = src; pings[i].kind = p[0]; }
        }
        return;
    }
    if (p[0] == 8) {                                   /* someone pings us: answer */
        u8 *o = frame_out + 34;
        if (len > ETH_MTU - 20) return;
        memcpy(o, p, len);
        o[0] = 0; put16(o + 2, 0); put16(o + 2, csum(o, len));
        ip_send(src, 1, len);
    } else if (p[0] == 0 && c_be16(p + 4) == 0xC01B) {  /* answer to our ping */
        u16 seq = c_be16(p + 6);
        int i = seq & 15;
        if (pings[i].seq == seq && pings[i].ip == src && !pings[i].got) { pings[i].got = ticks; pings[i].from = src; pings[i].kind = 0; }
    }
}
/* ttl 0 = normal; 1, 2, 3 ... = only that many routers far (traceroute) */
int net_ping_start_ttl(u32 ip, int ttl) {
    u8 *o = frame_out + 34;
    int i;
    if (net_state != NET_UP) return -1;
    i = ++ping_seq & 15;
    pings[i].seq = ping_seq; pings[i].ip = ip; pings[i].sent = ticks; pings[i].got = 0; pings[i].from = 0; pings[i].kind = 0;
    o[0] = 8; o[1] = 0; put16(o + 2, 0); put16(o + 4, 0xC01B); put16(o + 6, ping_seq);
    for (int k = 0; k < 32; k++) o[8 + k] = (u8)('a' + k % 26);
    put16(o + 2, csum(o, 40));
    if (ttl > 0 && ttl < 256) ip_ttl = (u8)ttl;
    ip_send(ip, 1, 40);
    return ping_seq;
}
int net_ping_start(u32 ip) { return net_ping_start_ttl(ip, 0); }
/* round trip in ms, or -1 = not yet. from: who answered; kind: 0 the computer itself,
   11 a router on the way (TTL ran out), 3 a router that cannot go on */
int net_ping_result_ex(int seq, u32 *from, int *kind) {
    int i = seq & 15;
    if (pings[i].seq != (u16)seq || !pings[i].got) return -1;
    if (from) *from = pings[i].from;
    if (kind) *kind = pings[i].kind;
    return (int)(pings[i].got - pings[i].sent);
}
int net_ping_result(int seq) { return net_ping_result_ex(seq, 0, 0); }

/* --- UDP --------------------------------------------------------------------- */
static void udp_send(u32 dst, u16 sport, u16 dport, int len) {    /* data at frame_out + 42 */
    u8 *u = frame_out + 34;
    put16(u, sport); put16(u + 2, dport); put16(u + 4, (u16)(8 + len)); put16(u + 6, 0);
    {
        u16 c = csum_l4(my_ip, dst, 17, u, 8 + len);
        put16(u + 6, c ? c : 0xFFFF);
    }
    ip_send(dst, 17, 8 + len);
}

/* --- DHCP: get an address from the router ----------------------------------- */
static u32 dhcp_xid, dhcp_offer, dhcp_server;
static int dhcp_phase, dhcp_tries;           /* 0 idle, 1 discover sent, 2 request sent, 3 bound */
static u64 dhcp_next, dhcp_renew;

static void dhcp_send(int type) {
    u8 *d = frame_out + 42, *o;
    memset(d, 0, 240);
    d[0] = 1; d[1] = 1; d[2] = 6;
    put32(d + 4, dhcp_xid);
    put16(d + 10, 0x8000);                              /* please answer by broadcast */
    if (dhcp_phase == 3) put32(d + 12, my_ip);
    memcpy(d + 28, nic.mac, 6);
    put32(d + 236, 0x63825363);
    o = d + 240;
    *o++ = 53; *o++ = 1; *o++ = (u8)type;
    *o++ = 61; *o++ = 7; *o++ = 1; memcpy(o, nic.mac, 6); o += 6;
    if (type == 3 && dhcp_phase != 3) {
        *o++ = 50; *o++ = 4; put32(o, dhcp_offer); o += 4;
        *o++ = 54; *o++ = 4; put32(o, dhcp_server); o += 4;
    }
    *o++ = 12; *o++ = 7; memcpy(o, "colibri", 7); o += 7;
    *o++ = 55; *o++ = 3; *o++ = 1; *o++ = 3; *o++ = 6;  /* want: mask, router, DNS */
    *o++ = 255;
    {
        u32 keep = my_ip;
        if (dhcp_phase != 3) my_ip = 0;
        udp_send(0xFFFFFFFF, 68, 67, (int)(o - d));
        my_ip = keep;
    }
}
static void dhcp_start(void) {
    dhcp_xid = (u32)(ticks * 2654435761u) ^ c_be32(nic.mac + 2);
    dhcp_phase = 1; dhcp_tries = 0;
    dhcp_send(1);
    dhcp_next = ticks + 2000;
    net_state = NET_DHCP;
}
static void dhcp_in(const u8 *d, int len) {
    const u8 *o, *end = d + len;
    int type = 0;
    u32 mask = 0, router = 0, dns = 0, server = 0, lease = 3600;
    if (len < 240 || d[0] != 2 || c_be32(d + 4) != dhcp_xid || c_be32(d + 236) != 0x63825363) return;
    for (o = d + 240; o < end && *o != 255; ) {
        int t = *o++, l;
        if (t == 0) continue;
        if (o >= end) break;
        l = *o++;
        if (o + l > end) break;
        if (t == 53 && l >= 1) type = o[0];
        if (t == 1 && l >= 4) mask = c_be32(o);
        if (t == 3 && l >= 4) router = c_be32(o);
        if (t == 6 && l >= 4) dns = c_be32(o);
        if (t == 54 && l >= 4) server = c_be32(o);
        if (t == 51 && l >= 4) lease = c_be32(o);
        o += l;
    }
    if (type == 2 && dhcp_phase == 1) {                 /* offer: ask for it */
        dhcp_offer = c_be32(d + 16); dhcp_server = server;
        dhcp_phase = 2; dhcp_tries = 0;
        dhcp_send(3);
        dhcp_next = ticks + 2000;
    } else if (type == 5 && (dhcp_phase == 2 || dhcp_phase == 3)) {   /* ack: we have it */
        int fresh = my_ip != c_be32(d + 16) || net_state != NET_UP;
        my_ip = c_be32(d + 16); my_mask = mask; my_gw = router; my_dns = dns ? dns : router;
        dhcp_phase = 3;
        if (lease < 60) lease = 60;
        dhcp_renew = ticks + (u64)lease * 500;          /* half the lease time */
        net_state = NET_UP;
        if (fresh) {
            klog("Net: address %u.%u.%u.%u, router %u.%u.%u.%u, DNS %u.%u.%u.%u", my_ip >> 24, (my_ip >> 16) & 255,
                 (my_ip >> 8) & 255, my_ip & 255, my_gw >> 24, (my_gw >> 16) & 255, (my_gw >> 8) & 255, my_gw & 255,
                 my_dns >> 24, (my_dns >> 16) & 255, (my_dns >> 8) & 255, my_dns & 255);
            toast(tr(nic_is_wifi ? "Connected to the internet (WiFi)" : "Connected to the internet (cable)"));
            arp_ask(my_gw);
        }
    } else if (type == 6 && dhcp_phase >= 2) {          /* nak: start over */
        my_ip = 0; dhcp_start();
    }
}
static void dhcp_tick(void) {
    if (dhcp_phase == 3) {
        if (ticks >= dhcp_renew) { dhcp_send(3); dhcp_renew = ticks + 60000; }
        return;
    }
    if (!dhcp_phase || ticks < dhcp_next) return;
    if (++dhcp_tries > 4) { dhcp_start(); dhcp_next = ticks + 8000; return; }
    dhcp_send(dhcp_phase == 1 ? 1 : 3);
    dhcp_next = ticks + 2000u * (u64)(dhcp_tries + 1);
}

/* --- DNS: names into addresses ------------------------------------------------ */
static int parse_ip(const char *s, u32 *ip);

/* The name server asked: one the user chose ("system.dns", e.g. 1.1.1.1: "sudo ip dns 1.1.1.1"), else the
   router's (DHCP). Looked up at every question, so a change counts at once. */
static u32 dns_server(void) {
    char t[20];
    u32 ip;
    int type;
    if (prefs_get("system.dns", &type, t, sizeof(t)) > 0 && type == C_PREF_TEXT && parse_ip(t, &ip)) return ip;
    return my_dns;
}
typedef struct { char name[128]; u32 ip; u16 id; int state; int tries; u64 sent, expires; } DnsEntry;
enum { DNS_FREE, DNS_ASKING, DNS_DONE, DNS_FAILED };
static DnsEntry dns_tab[16];
static u16 dns_id = 0x3A00;

static int name_eq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}
static void dns_ask(DnsEntry *e) {
    u8 *q = frame_out + 42, *p;
    const char *s = e->name;
    memset(q, 0, 12);
    put16(q, e->id); put16(q + 2, 0x0100); put16(q + 4, 1);
    p = q + 12;
    while (*s) {                                        /* www.example.com -> 3www7example3com0 */
        u8 *lenp = p++;
        int n = 0;
        while (*s && *s != '.' && n < 63) { *p++ = (u8)*s++; n++; }
        *lenp = (u8)n;
        if (*s == '.') s++;
    }
    *p++ = 0;
    put16(p, 1); put16(p + 2, 1); p += 4;
    udp_send(dns_server(), 0xC0DE, 53, (int)(p - q));
    dbg_dns_out++;
    e->sent = ticks; e->tries++;
}
static const u8 *dns_skip_name(const u8 *p, const u8 *end) {
    while (p < end) {
        if (*p == 0) return p + 1;
        if ((*p & 0xC0) == 0xC0) return p + 2;
        p += *p + 1;
    }
    return 0;
}
static void dns_in(const u8 *d, int len) {
    const u8 *p, *end = d + len;
    int an, i;
    DnsEntry *e = 0;
    if (len < 12) return;
    for (i = 0; i < 16; i++) if (dns_tab[i].state == DNS_ASKING && dns_tab[i].id == c_be16(d)) e = &dns_tab[i];
    if (!e) return;
    if ((d[3] & 15) != 0) { e->state = DNS_FAILED; e->expires = ticks + 10000; return; }   /* name unknown */
    an = c_be16(d + 6);
    p = dns_skip_name(d + 12, end);
    if (!p) return;
    p += 4;
    for (i = 0; i < an && p && p + 10 <= end; i++) {
        u16 type, cls, rl;
        u32 ttl;
        p = dns_skip_name(p, end);
        if (!p || p + 10 > end) break;
        type = c_be16(p); cls = c_be16(p + 2); ttl = c_be32(p + 4); rl = c_be16(p + 8);
        p += 10;
        if (p + rl > end) break;
        if (type == 1 && cls == 1 && rl == 4) {
            e->ip = c_be32(p); e->state = DNS_DONE;
            if (ttl < 30) ttl = 30;
            if (ttl > 3600) ttl = 3600;
            e->expires = ticks + (u64)ttl * 1000;
            return;
        }
        p += rl;
    }
    e->state = DNS_FAILED; e->expires = ticks + 10000;
}
static int parse_ip(const char *s, u32 *ip) {
    u32 v = 0, part = 0;
    int dots = 0, digits = 0;
    for (; *s; s++) {
        if (*s >= '0' && *s <= '9') { part = part * 10 + (u32)(*s - '0'); if (part > 255 || ++digits > 3) return 0; }
        else if (*s == '.' && digits) { v = v << 8 | part; part = 0; digits = 0; dots++; }
        else return 0;
    }
    if (dots != 3 || !digits) return 0;
    *ip = v << 8 | part;
    return 1;
}
/* 1 = done (ip set), 0 = still asking, <0 = error */
int net_dns(const char *name, u32 *ip) {
    DnsEntry *e = 0, *old;
    int i;
    if (parse_ip(name, ip)) return 1;
    if (strlen(name) >= 128 || !name[0]) return -C_EINVAL;
    if (net_state != NET_UP) return -C_ENETUNREACH;
    for (i = 0; i < 16; i++) if (dns_tab[i].state && name_eq(dns_tab[i].name, name)) e = &dns_tab[i];
    if (e && e->state != DNS_ASKING && ticks > e->expires) e->state = DNS_FREE, e = 0;
    if (e) {
        if (e->state == DNS_DONE) { *ip = e->ip; return 1; }
        if (e->state == DNS_FAILED) return -C_ENOENT;
        return 0;
    }
    old = &dns_tab[0];
    for (i = 0; i < 16; i++) {
        if (!dns_tab[i].state) { old = &dns_tab[i]; break; }
        if (dns_tab[i].state != DNS_ASKING && dns_tab[i].expires < old->expires) old = &dns_tab[i];
    }
    memset(old, 0, sizeof(*old));
    memcpy(old->name, name, strlen(name) + 1);
    old->id = dns_id++;
    old->state = DNS_ASKING;
    dns_ask(old);
    return 0;
}
static void dns_tick(void) {
    for (int i = 0; i < 16; i++) {
        DnsEntry *e = &dns_tab[i];
        if (e->state != DNS_ASKING || ticks - e->sent < 1500) continue;
        if (e->tries >= 4) { e->state = DNS_FAILED; e->expires = ticks + 5000; }
        else dns_ask(e);
    }
}

/* --- TCP ---------------------------------------------------------------------- */
#define TCP_MAX 24
#define TCP_HALF_MAX 6              /* connections others are still opening: never all places */
#define TCP_HALF_PER_SRC 3
/* How much may be on the way: the receive ring per connection is 1 MB, told to the other side with a
   window scale (RFC 7323; 64 KB without it allowed only a few MB/s from far servers). Segments that come
   out of order are kept at their place in the ring (up to TCP_OOO gaps) and taken in when the hole is
   filled -- dropping them made every lost packet in the WiFi cost the whole window again. */
#define TCP_RBUF (1u << 20)
#define TCP_SBUF (256u << 10)
#define TCP_RSHIFT 5                /* our window scale: 1 MB >> 5 fits the 16-bit field */
#define TCP_OOO 8
enum { TCP_FIN = 1, TCP_SYN = 2, TCP_RST = 4, TCP_PSH = 8, TCP_ACK = 16 };
enum { T_FREE, T_SYN_SENT, T_OPEN, T_CLOSED, T_RESET, T_SYN_RCVD };
typedef struct {
    int state, pid, closing;           /* closing: the program is done, finish politely */
    int listener;                      /* came in on a listening port: its number + 1, until accepted */
    u32 rip; u16 rport, lport;
    u32 iss, una, nxt, rcv_nxt;
    u32 peer_wnd; u16 mss;
    u8 *sbuf; u32 slen;                /* bytes from "una" on: sent but not acked, then unsent */
    u8 *rbuf; u32 rhead, rlen;         /* received, not read yet (ring) */
    int fin_in, fin_out, fin_acked;
    u64 rto_at; u32 rto; int tries;
    u64 born, quiet_since;
    u32 last_wnd;
    u8 ws_offer;                       /* our SYN / SYN-ACK says the window scale */
    u8 snd_shift, rcv_shift;           /* agreed scales (0 = none): theirs for peer_wnd, ours for what we tell */
    struct { u32 start, end; } ooo[TCP_OOO];   /* data kept beyond a hole, in sequence numbers */
    int nooo;
    int ack_due;                       /* segments taken in since our last ACK (one ACK for two, or at the end of a batch) */
} Tcp;
static Tcp tcps[TCP_MAX];
static u16 next_port = 49152;

static void tcp_seg(Tcp *c, int flags, u32 seq, const u8 *data, int len) {
    u8 *t = frame_out + 34;
    int syn = flags & TCP_SYN, hl = syn ? (c->ws_offer ? 28 : 24) : 20;
    u32 free = TCP_RBUF - c->rlen, told = syn ? free : free >> c->rcv_shift;   /* (a SYN's window is never scaled) */
    if (told > 65535) told = 65535;
    put16(t, c->lport); put16(t + 2, c->rport);
    put32(t + 4, seq); put32(t + 8, (flags & TCP_ACK) ? c->rcv_nxt : 0);
    t[12] = (u8)((hl / 4) << 4); t[13] = (u8)flags;
    put16(t + 14, (u16)told); put16(t + 16, 0); put16(t + 18, 0);
    if (syn) { t[20] = 2; t[21] = 4; put16(t + 22, 1460); }        /* MSS */
    if (syn && c->ws_offer) { t[24] = 1; t[25] = 3; t[26] = 3; t[27] = TCP_RSHIFT; }   /* NOP, window scale */
    if (len) memcpy(t + hl, data, len);
    put16(t + 16, csum_l4(my_ip, c->rip, 6, t, hl + len));
    c->last_wnd = syn ? told : told << c->rcv_shift;
    if (flags & TCP_ACK) c->ack_due = 0;               /* (every segment with ACK says it) */
    ip_send(c->rip, 6, hl + len);
}
static void tcp_ack(Tcp *c) { tcp_seg(c, TCP_ACK, c->nxt, 0, 0); }

/* send what the window allows */
static void tcp_output(Tcp *c) {
    u32 inflight, wnd;
    if (c->state != T_OPEN && c->state != T_CLOSED) return;
    inflight = c->nxt - c->una;
    if (c->fin_out) return;                             /* FIN sent: nothing after it */
    wnd = c->peer_wnd ? c->peer_wnd : 1;
    while (inflight < c->slen && inflight < wnd) {
        u32 n = c->slen - inflight;
        if (n > c->mss) n = c->mss;
        if (n > wnd - inflight) n = wnd - inflight;
        tcp_seg(c, TCP_PSH | TCP_ACK, c->nxt, c->sbuf + inflight, (int)n);
        if (c->una == c->nxt) c->rto_at = ticks + c->rto;
        c->nxt += n; inflight += n;
    }
    if (c->closing && !c->fin_out && c->slen == inflight && c->state == T_OPEN) {
        tcp_seg(c, TCP_FIN | TCP_ACK, c->nxt, 0, 0);                 /* FIN */
        c->nxt++; c->fin_out = 1;
        if (c->rto_at == 0 || c->una + 1 == c->nxt) c->rto_at = ticks + c->rto;
    }
}
static void tcp_free(Tcp *c) {
    u8 *s = c->sbuf, *r = c->rbuf;
    memset(c, 0, sizeof(*c));
    c->sbuf = s; c->rbuf = r;                           /* buffers stay for the next one */
}
static int tcp_ws_of(const u8 *t, int hl) {             /* the window scale option of their SYN, -1 = none */
    for (int o = 20; o + 1 < hl; ) {
        int k = t[o];
        if (k == 0) break;
        if (k == 1) { o++; continue; }
        if (t[o + 1] < 2) break;
        if (k == 3 && t[o + 1] == 3 && o + 3 <= hl) return t[o + 2] > 14 ? 14 : t[o + 2];
        o += t[o + 1];
    }
    return -1;
}
/* bytes into the receive ring at a distance from where the unread ones end (in two pieces round its end) */
static void ring_put(Tcp *c, u32 at, const u8 *d, u32 n) {
    u32 pos = (c->rhead + c->rlen + at) % TCP_RBUF, first = TCP_RBUF - pos < n ? TCP_RBUF - pos : n;
    memcpy(c->rbuf + pos, d, first);
    if (n > first) memcpy(c->rbuf, d + first, n - first);
}
/* what was kept beyond a hole now joins on: the hole is filled */
static void ooo_join(Tcp *c) {
    for (int again = 1; again; ) {
        again = 0;
        for (int i = 0; i < c->nooo; i++) {
            if ((int)(c->ooo[i].start - c->rcv_nxt) > 0) continue;            /* still beyond a hole */
            if ((int)(c->ooo[i].end - c->rcv_nxt) > 0) {
                u32 more = c->ooo[i].end - c->rcv_nxt;
                c->rlen += more; c->rcv_nxt += more;
            }
            c->ooo[i] = c->ooo[--c->nooo];
            again = 1;
            break;
        }
    }
}
static void ooo_keep(Tcp *c, u32 seq, u32 n) {
    u32 end = seq + n;
    for (int i = 0; i < c->nooo; i++)                   /* touches a kept piece: make it one */
        if ((int)(seq - c->ooo[i].end) <= 0 && (int)(end - c->ooo[i].start) >= 0) {
            if ((int)(seq - c->ooo[i].start) < 0) c->ooo[i].start = seq;
            if ((int)(end - c->ooo[i].end) > 0) c->ooo[i].end = end;
            return;
        }
    if (c->nooo < TCP_OOO) { c->ooo[c->nooo].start = seq; c->ooo[c->nooo].end = end; c->nooo++; }
}
static u16 tcp_mss_of(const u8 *t, int hl) {            /* the MSS option of the other side's SYN */
    u16 mss = 536;
    for (int o = 20; o + 1 < hl; ) {
        int k = t[o];
        if (k == 0) break;
        if (k == 1) { o++; continue; }
        if (t[o + 1] < 2) break;
        if (k == 2 && t[o + 1] == 4 && o + 4 <= hl) mss = c_be16(t + o + 2);
        o += t[o + 1];
    }
    return mss > 1460 ? 1460 : mss < 64 ? 536 : mss;    /* (0 would make tcp_output loop for ever) */
}
static void tcp_knock(u32 src, const u8 *t, int hl, u16 sport, u16 dport, u32 seq);
static int listen_queue(Tcp *c);
static void tcp_in(u32 src, u8 *t, int len) {
    u16 sport, dport;
    u32 seq, ack;
    int hl, flags, dlen;
    Tcp *c = 0;
    if (len < 20) return;
    sport = c_be16(t); dport = c_be16(t + 2); seq = c_be32(t + 4); ack = c_be32(t + 8);
    hl = (t[12] >> 4) * 4; flags = t[13];
    if (hl < 20 || hl > len) return;
    dlen = len - hl;
    for (int i = 0; i < TCP_MAX; i++)
        if (tcps[i].state && tcps[i].rip == src && tcps[i].rport == sport && tcps[i].lport == dport) c = &tcps[i];
    if (!c) {                                           /* (anything else to nobody: no answer at all) */
        if ((flags & (TCP_SYN | TCP_ACK | TCP_RST | TCP_FIN)) == TCP_SYN) tcp_knock(src, t, hl, sport, dport, seq);
        return;
    }
    c->quiet_since = ticks;
    if (flags & TCP_RST) {                                 /* RST: only with the right numbers, a guessed one is ignored */
        if (c->state == T_SYN_SENT ? ((flags & TCP_ACK) && ack == c->nxt) : seq == c->rcv_nxt) c->state = T_RESET;
        else if (c->state != T_SYN_SENT && seq - c->rcv_nxt < TCP_RBUF) tcp_ack(c);     /* close: say where we are */
        return;
    }
    if (c->state == T_SYN_RCVD) {                       /* someone connects to us: the third step */
        if ((flags & (TCP_SYN | TCP_ACK)) == TCP_SYN) { tcp_seg(c, TCP_SYN | TCP_ACK, c->iss, 0, 0); return; }         /* their SYN again: the answer again */
        if (!(flags & TCP_ACK) || ack != c->iss + 1) return;
        c->una = ack; c->state = T_OPEN; c->tries = 0; c->rto = 1000; c->rto_at = 0;
        if (!listen_queue(c)) { tcp_seg(c, TCP_RST | TCP_ACK, c->nxt, 0, 0); tcp_free(c); return; }
    }
    if (c->state == T_SYN_SENT) {
        if ((flags & (TCP_SYN | TCP_ACK)) != (TCP_SYN | TCP_ACK) || ack != c->iss + 1) return;
        c->una = c->nxt = ack;
        c->rcv_nxt = seq + 1;
        c->peer_wnd = c_be16(t + 14);
        c->mss = tcp_mss_of(t, hl);
        {   /* both said a window scale: from now on the windows are scaled */
            int ws = tcp_ws_of(t, hl);
            c->snd_shift = ws >= 0 ? (u8)ws : 0;
            c->rcv_shift = ws >= 0 ? TCP_RSHIFT : 0;
        }
        c->state = T_OPEN; c->tries = 0; c->rto = 1000; c->rto_at = 0;
        tcp_ack(c);
        tcp_output(c);
        return;
    }
    if (flags & TCP_ACK) {                                 /* ACK: drop what arrived */
        u32 acked = ack - c->una, sent = c->nxt - c->una;
        if (acked && acked <= sent) {
            u32 data = acked;
            if (c->fin_out && ack == c->nxt) { data--; c->fin_acked = 1; }
            if (data > c->slen) data = c->slen;
            memmove(c->sbuf, c->sbuf + data, c->slen - data);
            c->slen -= data;
            c->una = ack;
            c->tries = 0; c->rto = 1000;
            c->rto_at = c->una == c->nxt ? 0 : ticks + c->rto;
        }
        c->peer_wnd = (u32)c_be16(t + 14) << c->snd_shift;
    }
    if (dlen > 0 || (flags & TCP_FIN)) {
        int off = (int)(seq - c->rcv_nxt);
        const u8 *d = t + hl;
        u32 n = (u32)dlen;
        if (off < 0 && (int)n + off > 0) { d -= off; n += off; seq = c->rcv_nxt; off = 0; }   /* sent again, partly new */
        if (off == 0 && !c->fin_in) {
            u32 room = TCP_RBUF - c->rlen;
            if (n > room) n = room;
            ring_put(c, 0, d, n);
            c->rlen += n; c->rcv_nxt += n;
            ooo_join(c);
            if ((flags & TCP_FIN) && n == (u32)(dlen - (int)(d - (t + hl))) && !c->nooo) { c->rcv_nxt++; c->fin_in = 1; }
        } else if (off > 0 && n && !(flags & TCP_FIN) && !c->fin_in && (u32)off < TCP_RBUF - c->rlen) {
            u32 room = TCP_RBUF - c->rlen - (u32)off;    /* beyond a hole: keep it at its place */
            if (n > room) n = room;
            ring_put(c, (u32)off, d, n);
            ooo_keep(c, seq, n);
        }
        /* One ACK for two segments (as every TCP does; one for each overran the WiFi's queue to send and lost
           ACKs): the rest at the end of this batch (net_service). Out of order: at once -- repeated ACKs tell
           the sender which piece is missing. */
        if (off != 0 || c->nooo || (flags & (TCP_FIN | TCP_PSH)) || ++c->ack_due >= 2) tcp_ack(c);
    }
    tcp_output(c);
}
static void tcp_drop_queued(Tcp *c);
static void tcp_tick(void) {
    for (int i = 0; i < TCP_MAX; i++) {
        Tcp *c = &tcps[i];
        if (!c->state) continue;
        if (c->state == T_SYN_RCVD) {                   /* half open: the answer again, give up after 4 */
            if (ticks < c->rto_at) continue;
            if (++c->tries > 4) { tcp_free(c); continue; }
            tcp_seg(c, TCP_SYN | TCP_ACK, c->iss, 0, 0);
            c->rto_at = ticks + (1000u << c->tries);
            continue;
        }
        if (c->listener) {                              /* waits to be accepted */
            if (ticks - c->born > 30000 || c->state == T_RESET) { tcp_seg(c, TCP_RST | TCP_ACK, c->nxt, 0, 0); tcp_drop_queued(c); tcp_free(c); }
            continue;
        }
        if (!c->pid) {                                  /* program is gone: free when finished */
            if ((c->fin_acked && (c->fin_in || ticks - c->quiet_since > 2000)) || c->state == T_RESET ||
                ticks - c->quiet_since > 15000) { tcp_free(c); continue; }
        }
        if (c->state == T_RESET) continue;
        if (c->rto_at && ticks >= c->rto_at) {
            if (++c->tries > 8) { c->state = T_RESET; klog("Net: connection to port %u timed out", c->rport); continue; }
            c->rto = c->rto < 8000 ? c->rto * 2 : 16000;
            c->rto_at = ticks + c->rto;
            if (c->state == T_SYN_SENT) { tcp_seg(c, TCP_SYN, c->iss, 0, 0); continue; }
            /* go back: send again from the first unacked byte */
            if (c->fin_out && c->slen == 0) { tcp_seg(c, TCP_FIN | TCP_ACK, c->una, 0, 0); continue; }
            c->nxt = c->una; c->fin_out = 0;
            tcp_output(c);
        }
        if (c->state == T_OPEN && c->last_wnd < 4096 && TCP_RBUF - c->rlen >= 16384) tcp_ack(c);  /* window opened again */
    }
}

/* A connection's send and receive buffers (kept for the next connection in this place). 1 = there */
static int tcp_buffers(Tcp *c) {
    if (!c->sbuf) c->sbuf = kmalloc(TCP_SBUF);
    if (!c->rbuf) c->rbuf = kmalloc(TCP_RBUF);
    return c->sbuf && c->rbuf;
}

int net_tcp_open(int pid, u32 ip, int port) {
    Tcp *c = 0;
    if (net_state != NET_UP) return -C_ENETUNREACH;
    if (port <= 0 || port > 65535 || !ip) return -C_EINVAL;
    for (int i = 0; i < TCP_MAX; i++) if (!tcps[i].state) { c = &tcps[i]; break; }
    if (!c) return -C_EMFILE;
    if (!tcp_buffers(c)) return -C_ENOMEM;
    c->state = T_SYN_SENT; c->pid = pid;
    c->rip = ip; c->rport = (u16)port; c->lport = next_port;
    next_port = next_port >= 65000 ? 49152 : next_port + 1;
    c->iss = (u32)random_u64();                         /* a start nobody can guess */
    c->una = c->iss; c->nxt = c->iss + 1;
    c->rto = 1000; c->rto_at = ticks + 1000; c->tries = 0;
    c->born = c->quiet_since = ticks;
    c->mss = 536;
    c->ws_offer = 1;
    tcp_seg(c, TCP_SYN, c->iss, 0, 0);                     /* SYN */
    return (int)(c - tcps);
}
static Tcp *tcp_get(int pid, int h) {
    if (h < 0 || h >= TCP_MAX || !tcps[h].state || tcps[h].pid != pid) return 0;
    return &tcps[h];
}
/* 0 connecting, 1 open, <0 failed */
int net_tcp_status(int pid, int h) {
    Tcp *c = tcp_get(pid, h);
    if (!c) return -C_EBADF;
    if (c->state == T_SYN_SENT) return 0;
    if (c->state == T_RESET) return c->una == c->iss ? -C_ECONNREFUSED : -C_ECONNRESET;
    return 1;
}
/* bytes taken (0 = buffer full, wait), <0 error */
int net_tcp_send(int pid, int h, const u8 *data, int len) {
    Tcp *c = tcp_get(pid, h);
    u32 room;
    if (!c) return -C_EBADF;
    if (c->state == T_RESET) return -C_ECONNRESET;
    if (c->state != T_OPEN || c->closing) return -C_ENOTCONN;
    room = TCP_SBUF - c->slen;
    if ((u32)len > room) len = (int)room;
    memcpy(c->sbuf + c->slen, data, len);
    c->slen += len;
    tcp_output(c);
    return len;
}
/* bytes read, 0 = nothing yet, -1 = other side finished, <-1 error */
int net_tcp_recv(int pid, int h, u8 *out, int max) {
    Tcp *c = tcp_get(pid, h);
    int n;
    if (!c) return -C_EBADF;
    if (c->rlen == 0) {
        if (c->fin_in) return -1;
        if (c->state == T_RESET) return -C_ECONNRESET;
        return 0;
    }
    n = (int)c->rlen < max ? (int)c->rlen : max;
    {
        u32 first = TCP_RBUF - c->rhead < (u32)n ? TCP_RBUF - c->rhead : (u32)n;
        memcpy(out, c->rbuf + c->rhead, first);
        if ((u32)n > first) memcpy(out + first, c->rbuf, n - first);
    }
    c->rhead = (c->rhead + n) % TCP_RBUF; c->rlen -= n;
    if (c->last_wnd < TCP_RBUF / 4 && TCP_RBUF - c->rlen >= TCP_RBUF / 2) tcp_ack(c);   /* tell: room again */
    return n;
}
/* for poll: 1 = bytes to read, -1 = the other side finished or reset, 0 = nothing yet */
int net_tcp_readable(int pid, int h) {
    Tcp *c = tcp_get(pid, h);
    if (!c) return -1;
    if (c->rlen) return 1;
    return c->fin_in || c->state == T_RESET ? -1 : 0;
}
void net_tcp_close(int pid, int h) {
    Tcp *c = tcp_get(pid, h);
    if (!c) return;
    c->pid = 0; c->quiet_since = ticks;
    if (c->state == T_OPEN) { c->closing = 1; tcp_output(c); }
    else if (c->state != T_RESET) { c->state = T_RESET; }
}
/* --- Listening ports: other computers connect to this one ------------------------ */
#define LISTEN_MAX 4
#define LISTEN_QUEUE 4
static struct { int pid; u16 port; int queue[LISTEN_QUEUE]; int n; } listens[LISTEN_MAX];

static int listen_queue(Tcp *c) {
    int l = c->listener - 1;
    if (l < 0 || !listens[l].pid || listens[l].n >= LISTEN_QUEUE) return 0;
    listens[l].queue[listens[l].n++] = (int)(c - tcps);
    return 1;
}
static void tcp_drop_queued(Tcp *c) {                   /* it gave up before anyone accepted it */
    int l = c->listener - 1, me = (int)(c - tcps), k = 0;
    for (int i = 0; i < listens[l].n; i++) if (listens[l].queue[i] != me) listens[l].queue[k++] = listens[l].queue[i];
    listens[l].n = k;
}
int net_tcp_listen(int pid, int port) {
    int place = -1;
    if (port <= 0 || port > 65535) return -C_EINVAL;
    for (int i = 0; i < LISTEN_MAX; i++) {
        if (listens[i].pid && listens[i].port == port) return -C_EBUSY;
        if (!listens[i].pid && place < 0) place = i;
    }
    if (place < 0) return -C_EMFILE;
    listens[place].pid = pid; listens[place].port = (u16)port; listens[place].n = 0;
    klog("Net: program %d listens on TCP port %d", pid, port);
    return place;
}
/* a connection handle, -C_EAGAIN = nobody yet */
int net_tcp_accept(int pid, int l, u32 *ip, u32 *port) {
    Tcp *c;
    int h;
    if (l < 0 || l >= LISTEN_MAX || listens[l].pid != pid) return -C_EBADF;
    if (!listens[l].n) return -C_EAGAIN;
    h = listens[l].queue[0];
    c = &tcps[h];
    tcp_drop_queued(c);
    c->listener = 0; c->pid = pid; c->quiet_since = ticks;
    *ip = c->rip; *port = c->rport;
    return h;
}
void net_tcp_unlisten(int pid, int l) {
    if (l < 0 || l >= LISTEN_MAX || listens[l].pid != pid) return;
    for (int i = 0; i < TCP_MAX; i++)                   /* connections nobody took: hang up */
        if (tcps[i].state && tcps[i].listener == l + 1) { tcp_seg(&tcps[i], TCP_RST | TCP_ACK, tcps[i].nxt, 0, 0); tcp_free(&tcps[i]); }
    listens[l].pid = 0; listens[l].n = 0;
}

/* Someone knocks (a SYN without a connection). Nobody listens there: no answer, as if no PC were here. */
static void tcp_knock(u32 src, const u8 *t, int hl, u16 sport, u16 dport, u32 seq) {
    Tcp *c = 0, *oldest = 0;
    int l = -1, half = 0, from_src = 0;
    for (int i = 0; i < LISTEN_MAX; i++) if (listens[i].pid && listens[i].port == dport) l = i;
    if (l < 0) return;
    for (int i = 0; i < TCP_MAX; i++) {
        if (tcps[i].state != T_SYN_RCVD) continue;
        half++;
        if (tcps[i].rip == src) from_src++;
        if (!oldest || tcps[i].born < oldest->born) oldest = &tcps[i];
    }
    if (from_src >= TCP_HALF_PER_SRC) return;           /* one sender may not take all the places */
    if (half >= TCP_HALF_MAX) { tcp_free(oldest); c = oldest; }
    else for (int i = 0; i < TCP_MAX && !c; i++) if (!tcps[i].state) c = &tcps[i];
    if (!c) return;
    if (!tcp_buffers(c)) return;
    c->state = T_SYN_RCVD; c->listener = l + 1;
    c->rip = src; c->rport = sport; c->lport = dport;
    c->iss = (u32)random_u64();
    c->una = c->iss; c->nxt = c->iss + 1; c->rcv_nxt = seq + 1;
    c->peer_wnd = c_be16(t + 14); c->mss = tcp_mss_of(t, hl);
    {   /* they said a window scale: ours too in the answer, both from now on */
        int ws = tcp_ws_of(t, hl);
        c->ws_offer = ws >= 0;
        c->snd_shift = ws >= 0 ? (u8)ws : 0;
        c->rcv_shift = ws >= 0 ? TCP_RSHIFT : 0;
    }
    c->rto = 1000; c->rto_at = ticks + 1000;
    c->born = c->quiet_since = ticks;
    tcp_seg(c, TCP_SYN | TCP_ACK, c->iss, 0, 0);                     /* SYN + ACK */
}

void net_process_gone(int pid) {
    for (int l = 0; l < LISTEN_MAX; l++) if (listens[l].pid == pid) net_tcp_unlisten(pid, l);
    for (int i = 0; i < TCP_MAX; i++)
        if (tcps[i].state && tcps[i].pid == pid) {
            Tcp *c = &tcps[i];
            if (c->state == T_OPEN || c->state == T_SYN_SENT) tcp_seg(c, TCP_RST | TCP_ACK, c->nxt, 0, 0);   /* RST */
            c->pid = 0; c->state = T_RESET;
        }
}

/* ========================================================================
   Receiving + the regular work
   ======================================================================== */
static void ip_in(u8 *h, int len) {
    int hl, tot, proto;
    u32 src, dst;
    if (len < 20 || (h[0] >> 4) != 4) return;
    hl = (h[0] & 15) * 4; tot = c_be16(h + 2);
    if (hl < 20 || tot > len || tot < hl) return;
    if (c_be16(h + 6) & 0x3FFF) return;                  /* pieces of a split packet: not supported */
    proto = h[9]; src = c_be32(h + 12); dst = c_be32(h + 16);
    dbg_ip_in++;
    if (dst != my_ip && dst != 0xFFFFFFFF && my_ip && (dst | my_mask) != 0xFFFFFFFF) return;
    dbg_ip_mine++;
    if (proto == 1) dbg_icmp_in++;
    if (proto == 6) dbg_tcp_in++;
    if (proto == 1) icmp_in(src, h + hl, tot - hl);
    else if (proto == 6 && my_ip && dst == my_ip) tcp_in(src, h + hl, tot - hl);
    else if (proto == 17 && tot - hl >= 8) {
        u8 *u = h + hl;
        int ul = c_be16(u + 4);
        if (ul < 8 || ul > tot - hl) return;
        if (c_be16(u + 2) == 68 && c_be16(u) == 67) dhcp_in(u + 8, ul - 8);
        else if (c_be16(u + 2) == 0xC0DE && c_be16(u) == 53) { dbg_dns_in++; dns_in(u + 8, ul - 8); }
    }
}

static int net_lock;
static u64 link_checked;
static int link_was;

static u64 traffic_at;                  /* when the last frame came (net_busy: the kernel loop looks often then) */
void net_service(void) {
    u64 f;
    int n, k;
    wifi_service();
    if (!have_nic) return;
    f = irq_save();
    if (net_lock) { irq_restore(f); return; }
    net_lock = 1;
    for (k = 0; k < 512 && (n = nic.recv(frame_in)) != 0; k++) {
        if (n < 14) continue;
        traffic_at = ticks;
        rx_count++;
        rx_bytes += (u64)n;
        if (c_be16(frame_in + 12) == 0x0806) arp_in(frame_in + 14, n - 14);
        else if (c_be16(frame_in + 12) == 0x0800) ip_in(frame_in + 14, n - 14);
    }
    for (int i = 0; i < TCP_MAX; i++)                   /* what came in this batch and is not acked yet */
        if (tcps[i].ack_due && (tcps[i].state == T_OPEN || tcps[i].state == T_CLOSED)) tcp_ack(&tcps[i]);
    if (ticks - link_checked >= 500) {
        int up = nic.link();
        link_checked = ticks;
        if (up && !link_was) { klog(nic_is_wifi ? "Net: WiFi connected" : "Net: cable connected"); dhcp_start(); }
        if (!up && link_was) {
            klog(nic_is_wifi ? "Net: WiFi lost" : "Net: cable unplugged");
            net_state = NET_NOLINK; dhcp_phase = 0; my_ip = 0;
        }
        link_was = up;
    }
    {   /* no address after 10 s: write down what the card is doing (for the next try) */
        static int told;
        if (!told && net_state != NET_UP && ticks > 12000) {
            told = 1;
            klog("Net: still no address (state %d, link %d, %lu in, %lu out)", net_state, nic.link(), rx_count, tx_count);
            if (rt_base)
                klog("Net: RTL cmd %02x phy %02x txcfg %08x rxcfg %08x isr %08x cplus %04x tx0 %08x rx0 %08x rx1 %08x",
                     R8(rt_base, 0x37), R8(rt_base, 0x6C), R32(rt_base, 0x40), R32(rt_base, 0x44),
                     rt_8125 ? R32(rt_base, 0x3C) : R16(rt_base, 0x3E), R16(rt_base, 0xE0),
                     rt_tx[0].opts1, rt_rx[0].opts1, rt_rx[1].opts1);
            if (e_base)
                klog("Net: Intel status %08x rctl %08x TDH %u TDT %u RDH %u RDT %u",
                     R32(e_base, 8), R32(e_base, 0x100), R32(e_base, 0x3810), R32(e_base, 0x3818), R32(e_base, 0x2810), R32(e_base, 0x2818));
        }
    }
    dhcp_tick();
    if (net_state == NET_UP) { dns_tick(); tcp_tick(); }
    net_lock = 0;
    irq_restore(f);
}

/* the desktop loop should come back soon? */
/* 2 = frames are coming right now (look every millisecond), 1 = connections open, 0 = quiet */
int net_busy(void) {
    if (!have_nic) return 0;
    if (traffic_at && ticks - traffic_at < 300) return 2;
    if (net_state == NET_DHCP) return 1;
    for (int i = 0; i < TCP_MAX; i++) if (tcps[i].state) return 1;
    for (int i = 0; i < 16; i++) if (dns_tab[i].state == DNS_ASKING) return 1;
    return 0;
}

void net_info(CNetInfo *o) {
    memset(o, 0, sizeof(*o));
    o->wifi = nic_is_wifi;
    o->state = !have_nic ? 0 : net_state;
    o->ip = my_ip; o->mask = my_mask; o->gateway = my_gw; o->dns = dns_server();
    memcpy(o->mac, nic.mac, 6);
    memcpy(o->card, nic.name, sizeof(o->card));
    o->rx = rx_count; o->tx = tx_count;
    o->rx_bytes = rx_bytes; o->tx_bytes = tx_bytes;
}

/* The device manager (hardware.c) starts the cable card (net_card_start);
   then this sets up the network on it */
void net_init(void) {
    if (!have_nic) { net_state = NET_NONE; return; }
    waiting = kmalloc(sizeof(Waiting) * WAITING);
    net_state = NET_NOLINK;
    klog("Net: %s, MAC %02x:%02x:%02x:%02x:%02x:%02x", nic.name, nic.mac[0], nic.mac[1], nic.mac[2],
         nic.mac[3], nic.mac[4], nic.mac[5]);
}

/* The WiFi (wifi.c) joined a network: from now on it is the network card
   (a cable card without a cable stays unused). */
/* a cable is in and works (then the WiFi need not join by itself) */
int net_cable_up(void) { return have_nic && !nic_is_wifi && link_was; }

void net_use_wifi(const char *name, const u8 *mac, int (*send)(const void *, int), int (*recv)(u8 *), int (*link)(void)) {
    u64 f = irq_save();
    memset(&nic, 0, sizeof(nic));
    for (int i = 0; name[i] && i < (int)sizeof(nic.name) - 1; i++) nic.name[i] = name[i];
    memcpy(nic.mac, mac, 6);
    nic.send = send; nic.recv = recv; nic.link = link;
    have_nic = 1;
    nic_is_wifi = 1;
    net_state = NET_NOLINK; dhcp_phase = 0; my_ip = 0;
    link_was = 0; link_checked = 0;
    klog("Net: using the WiFi (%s)", name);
    irq_restore(f);
}

/* counters for "wifi debug": where do packets get lost? */
static int dbg_add(char *out, int max, int n, const char *f, ...) {
    va_list va;
    if (n >= max - 1) return n;
    va_start(va, f);
    n += vformat(out + n, max - n, f, va);
    va_end(va);
    return n < max ? n : max - 1;
}
int net_debug_text(char *out, int max, int n) {
    ArpEntry *e = my_gw ? arp_find(my_gw) : 0;
    int w = 0;
    for (int i = 0; waiting && i < WAITING; i++) if (waiting[i].len) w++;
    n = dbg_add(out, max, n, "Colibri: %lu in (IP %lu, for me %lu, ARP %lu, ping %lu, TCP %lu), %lu out\n",
                rx_count, dbg_ip_in, dbg_ip_mine, dbg_arp_in, dbg_icmp_in, dbg_tcp_in, tx_count);
    n = dbg_add(out, max, n, "Name questions (DNS): %lu asked, %lu answers; router address %s", dbg_dns_out, dbg_dns_in,
                e ? "known" : "NOT known (no ARP answer)");
    if (e) n = dbg_add(out, max, n, " %02x:%02x:%02x:%02x:%02x:%02x", e->mac[0], e->mac[1], e->mac[2], e->mac[3], e->mac[4], e->mac[5]);
    n = dbg_add(out, max, n, "; %d packets waiting; my MAC %02x:%02x:%02x:%02x:%02x:%02x\n", w,
                nic.mac[0], nic.mac[1], nic.mac[2], nic.mac[3], nic.mac[4], nic.mac[5]);
    return n;
}
