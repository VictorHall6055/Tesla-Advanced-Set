#ifndef CARWITH_STAGE4_IPC_H
#define CARWITH_STAGE4_IPC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* X11 properties & events between carwith-link <-> carwith-view <-> libCarWithView.so */
#define CARWITH_SURFACE_ATOM     "_CARWITH_SURFACE_V1"     /* CARDINAL[6]: view_win, pixmap, pix_w, pix_h, win_w, win_h */
#define CARWITH_FRAME_ATOM       "_CARWITH_FRAME_V1"       /* ClientMessage: l[0]=seq, l[1]=dec_w, l[2]=dec_h, l[3]=flags, l[4]=fps */
#define CARWITH_LINK_STAT_ATOM   "_CARWITH_LINK_STATUS_V1" /* CARDINAL[4]: state, dec_w, dec_h, fps */
#define CARWITH_LINK_PEER_ATOM   "_CARWITH_LINK_PEER_V1"   /* UTF8/STRING: peer description */
#define CARWITH_WHEEL_ATOM       "_CARWITH_WHEEL_V1"       /* CARDINAL[4]: seq, keycode, action, raw_state */

/* Unix DGRAM socket (created under /tmp/carwith-0.1.0/run/, tracked in state for uninstall.sh) */
#define CARWITH_RUN_DIR          "/tmp/carwith-0.1.0/run"
#define CARWITH_LINK_SOCK_PATH   "/tmp/carwith-0.1.0/run/link_cmd.sock"
#define STAGE4_SETTINGS_FILE     "/tmp/carwith-0.1.0/settings.conf"

#define CW_LINK_CMD_MAGIC        0x43574C34u /* "CWL4" */

enum CwLinkState {
    CW_LINK_IDLE      = 0,
    CW_LINK_AOA_WAIT  = 1,
    CW_LINK_AUTH      = 2,
    CW_LINK_STREAMING = 3,
    CW_LINK_ERROR     = 4
};

enum CwLinkCmdKind {
    CW_CMD_TOUCH      = 1,
    CW_CMD_KEY        = 2,
    CW_CMD_VISIBLE    = 3,
    CW_CMD_THEME      = 4,
    CW_CMD_GEAR       = 5,
    CW_CMD_IDR        = 6,
    CW_CMD_DISCONNECT = 7,
    CW_CMD_RECONNECT  = 8,
    CW_CMD_AP_APPLY   = 9,
    CW_CMD_REPAIR     = 10,
    CW_CMD_UNPAIR     = 11
};

/* Android + ICCOA keycodes used by CW_CMD_KEY */
enum CwIccoaKey {
    CW_KEY_BACK       = 4,
    CW_KEY_CALL       = 5,
    CW_KEY_ENDCALL    = 6,
    CW_KEY_PLAY_PAUSE = 85,
    CW_KEY_NEXT       = 87,
    CW_KEY_PREV       = 88,
    CW_KEY_VOICE      = 8112 /* ICCOA_KEY_VR_START */
};

enum CwKeyAction {
    CW_KEY_ACT_DOWN  = 0,
    CW_KEY_ACT_UP    = 1,
    CW_KEY_ACT_CLICK = 2
};

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t kind;
    uint16_t flags;
    int32_t  arg0;
    int32_t  arg1;
    int32_t  x0;
    int32_t  y0;
    int32_t  x1;
    int32_t  y1;
} CwLinkCmdPkt; /* 32 bytes */

#ifdef __cplusplus
}
#endif

#endif /* CARWITH_STAGE4_IPC_H */
