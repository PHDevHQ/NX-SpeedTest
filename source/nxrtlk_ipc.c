#include "nxrtlk_ipc.h"
#include <string.h>

/*
 * Queries PHDevHQ/NX-Realtek's custom IPC service "nxrtlk" command 0 (GetStatus).
 * Opens and closes the session immediately so we never exhaust StatusMaxSessions (4)
 * when a Tesla overlay or other client is also polling nxrtlk.
 */
bool nxrtlk_poll(NxRealtekSnapshot *out) {
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    Service srv;
    memset(&srv, 0, sizeof(srv));
    Result rc = smGetService(&srv, "nxrtlk");
    if (R_FAILED(rc)) {
        return false;
    }

    rc = serviceDispatch(&srv, 0,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers = { { &out->status, sizeof(out->status) } },
    );

    serviceClose(&srv);

    if (R_FAILED(rc) || out->status.struct_version != 1) {
        return false;
    }

    out->available = true;
    return true;
}

const char *nxrtlk_mode_str(u8 mode) {
    switch (mode) {
        case 0: return "OFF";
        case 1: return "LINK_TEST";
        case 2: return "BRIDGE";
        default: return "?";
    }
}

const char *nxrtlk_link_state_str(u8 state) {
    switch (state) {
        case 0: return "IDLE";
        case 1: return "INIT";
        case 2: return "UP";
        case 3: return "FAILED";
        default: return "?";
    }
}

const char *nxrtlk_proto_str(u8 proto) {
    switch (proto) {
        case 0: return "NONE";
        case 1: return "RNDIS";
        case 2: return "NCM";
        case 3: return "CDC-ECM";
        default: return "?";
    }
}

const char *nxrtlk_mem_mode_str(u8 mode) {
    switch (mode) {
        case 1: return "MAP (optimo)";
        case 2: return "DEBUG (fallback lento)";
        case 3: return "FAILED";
        default: return "UNKNOWN";
    }
}
