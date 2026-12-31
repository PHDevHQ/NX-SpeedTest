#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <switch.h>

/*
 * Exact binary layout of ams::ubt::Status exposed by PHDevHQ/NX-Realtek
 * via Horizon IPC service "nxrtlk" (command 0: GetStatus, OutBuffer 0xA0 bytes).
 */
typedef struct {
    u32  struct_version;     /* 0x00: = 1 */
    u32  module_version;     /* 0x04: 0x000100 = 0.1.0 */
    u8   mode;               /* 0x08: 0=Off, 1=LinkTest, 2=Bridge */
    u8   bridge_enabled;     /* 0x09 */
    u8   link_state;         /* 0x0A: 0=Idle, 1=Init, 2=Up, 3=Failed */
    u8   link_protocol;      /* 0x0B: 0=None, 1=RNDIS, 2=NCM, 3=ECM */
    u16  phone_vid;          /* 0x0C: 0x0BDA */
    u16  phone_pid;          /* 0x0E: 0x8152 */
    u8   mac[6];             /* 0x10..0x15 */
    u8   eth_session_open;   /* 0x16 */
    u8   eth_filter_count;   /* 0x17 */
    u8   virt_attached;      /* 0x18 */
    u8   virt_acquired;      /* 0x19 */
    u8   virt_rx_enabled;    /* 0x1A */
    u8   memory_mode;        /* 0x1B: 0=Unknown, 1=Map, 2=Debug, 3=Failed */
    u16  emu_vid;            /* 0x1C: 0x0B95 */
    u16  emu_pid;            /* 0x1E: 0x7720 / 0x772A / 0x772B / 0x7E2B */
    u32  last_error;         /* 0x20 */
    u32  dhcp_offer_ip;      /* 0x24 */
    u32  ctrl_requests;      /* 0x28 */
    u32  unknown_requests;   /* 0x2C */
    u64  rx_packets;         /* 0x30: USB adapter -> Switch */
    u64  rx_bytes;           /* 0x38 */
    u64  tx_packets;         /* 0x40: Switch -> USB adapter */
    u64  tx_bytes;           /* 0x48 */
    u64  rx_dropped;         /* 0x50 */
    u64  tx_dropped;         /* 0x58 */
    char message[64];        /* 0x60..0x9F */
} NxRealtekStatus;

_Static_assert(sizeof(NxRealtekStatus) == 0xA0, "NxRealtekStatus size mismatch with NX-Realtek");

typedef struct {
    bool available;
    NxRealtekStatus status;
} NxRealtekSnapshot;

bool nxrtlk_poll(NxRealtekSnapshot *out);
const char *nxrtlk_mode_str(u8 mode);
const char *nxrtlk_link_state_str(u8 state);
const char *nxrtlk_proto_str(u8 proto);
const char *nxrtlk_mem_mode_str(u8 mode);
