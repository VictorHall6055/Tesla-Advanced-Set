#ifndef CARWITH_PROTOCOL_H
#define CARWITH_PROTOCOL_H

#include <stdint.h>

/* X11 root-window properties shared between libCarWithView.so and carwith-view */
#define CARWITH_LAYOUT_ATOM      "_CARWITH_LAYOUT_V1"      /* CARDINAL[6]: w, h, flags, gear, day_mode, yield_count */
#define CARWITH_REQUEST_ATOM     "_CARWITH_REQUEST_V1"     /* CARDINAL[1] */
#define CARWITH_LAST_LAYOUT_ATOM "_CARWITH_LAST_LAYOUT_V1" /* CARDINAL[1]: 0=split, 1=fullscreen */
#define CARWITH_RESTORE_ATOM     "_CARWITH_RESTORE_V1"     /* CARDINAL[3]: auto_restore, delay_sec, remember_layout */
#define CARWITH_TWEAKS_ATOM      "_CARWITH_TWEAKS_V1"      /* CARDINAL[4]: theater_drive, horn_drive, seat_adjust, block_ota */
#define CARWITH_DIAG_ATOM        "_CARWITH_DIAG_V1"        /* CARDINAL[4]: abi_ok, reverse_yields, reverse_restores, countdown */
#define CARWITH_SCHED_ATOM       "_CARWITH_SCHED_STATUS_V1"/* STRING */
#define CARWITH_TOUCH_ATOM       "_CARWITH_TOUCH_V1"       /* ClientMessage multitouch */
#define CARWITH_DRAG_ATOM        "_CARWITH_DRAG_V1"        /* CARDINAL[2]: active(0/1), permille(0..1000) */
#define CARWITH_SETTINGS_TOUCH_ATOM  "_CARWITH_SETTINGS_TOUCH_V1"  /* ClientMessage touch for Settings app */
#define CARWITH_SETTINGS_LAYOUT_ATOM "_CARWITH_SETTINGS_LAYOUT_V1" /* CARDINAL[4]: w, h, active, day_mode */

/* Request codes written to CARWITH_REQUEST_ATOM */
enum CarWithRequest {
    CW_REQ_NONE        = 0,
    CW_REQ_FULLSCREEN  = 1,
    CW_REQ_SPLIT       = 2,
    CW_REQ_DISMISS     = 3,
    CW_REQ_OPEN        = 4,
    CW_REQ_TOGGLE_SIZE = 5,
    CW_REQ_UNINSTALL   = 6
};

/* Saved layout mode */
enum CarWithLayoutMode {
    CW_LAYOUT_SPLIT = 0,
    CW_LAYOUT_FULL  = 1
};

/* Gear values (mirroring QtCar VAPI_shiftState) */
enum CarWithGear {
    CW_GEAR_UNKNOWN = 0,
    CW_GEAR_P       = 1,
    CW_GEAR_R       = 2,
    CW_GEAR_N       = 3,
    CW_GEAR_D       = 4
};

/* Flags in CARWITH_LAYOUT_ATOM[2] */
#define CW_FLAG_ACTIVE            (1u << 0)
#define CW_FLAG_FULLSCREEN        (1u << 1)
#define CW_FLAG_MULTITOUCH        (1u << 2)
#define CW_FLAG_REVERSE_YIELD     (1u << 3)
#define CW_FLAG_ALERT_YIELD       (1u << 4)
#define CW_FLAG_PARK_YIELD        (1u << 5)
#define CW_FLAG_BLINDSPOT_YIELD   (1u << 6)
#define CW_FLAG_VOICE_ACTIVE      (1u << 7)
#define CW_FLAG_DAY_MODE          (1u << 8)
#define CW_FLAG_COUNTDOWN_ACTIVE  (1u << 9)
#define CW_FLAG_HMI_BLOCKED       (1u << 10)

/* Touch phase for CARWITH_TOUCH_ATOM */
#define CW_TOUCH_DOWN    1
#define CW_TOUCH_MOVE    2
#define CW_TOUCH_UP      3
#define CW_TOUCH_CANCEL  4
#define CW_TOUCH_SECOND  0x100

#endif /* CARWITH_PROTOCOL_H */
