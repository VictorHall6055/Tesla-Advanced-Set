#ifndef CARWITH_BUILD_H
#define CARWITH_BUILD_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
#include <link.h>
#include <cstring>
#include <cstdio>
#endif

/* Target: 2021 Tesla MCU2 (Intel Atom A3950), Firmware feature-2026.2.11-605-882e7692ee */
#define CARWITH_VERSION          "0.1.0"
#define CARWITH_APP_NAME         "CarWith"
#define CARWITH_VIEW_NAME        "CarWithView"
#define CARWITH_SETTINGS_APP_NAME  "CW Settings"
#define CARWITH_SETTINGS_VIEW_NAME "CarWithSettingsView"
#define CARWITH_STAGE_DIR        "/tmp/carwith-0.1.0"
#define CARWITH_STATE_FILE       "/tmp/carwith-0.1.0/state"
#define CARWITH_CB_FILE          "/tmp/carwith-0.1.0/circuit_breaker"
#define CARWITH_SETTINGS_FILE    "/tmp/carwith-0.1.0/settings.conf"
#define CARWITH_SOCKET_PATH      "/run/carwith-rootd.sock"
#define CARWITH_APPS_MOUNT       "/usr/tesla/UI/apps"
#define CARWITH_PLUGIN_DIR       "/usr/tesla/UI/apps/CarWith"
#define CARWITH_ICON_PATH        "/usr/tesla/UI/apps/CarWith/carwith_160.png"
#define CARWITH_VIEW_SO_PATH     "/usr/tesla/UI/apps/CarWith/libCarWithView.so"
#define CARWITH_SCHED_SO_PATH    "/usr/tesla/UI/apps/CarWith/carwith_sched4.so"
#define CARWITH_SCHED_SYM        "carwith_schedule"
#define CARWITH_SETTINGS_PLUGIN_DIR "/usr/tesla/UI/apps/CarWithSettings"
#define CARWITH_SETTINGS_ICON_PATH  "/usr/tesla/UI/apps/CarWithSettings/carwith_settings_160.png"
#define CARWITH_SETTINGS_SO_PATH    "/usr/tesla/UI/apps/CarWithSettings/libCarWithSettings.so"

/* Verified Atom 2026.2.11 GNU Build IDs (40-char SHA1 hex) */
#define CARWITH_BUILDID_QTCAR    "d19e8843e89d4246f3103ffde8544ae5a66d992e"
#define CARWITH_BUILDID_GUI      "a0f0b70a24bc6344f3944aaa18e98f87c8db7ae2"
#define CARWITH_BUILDID_UIFW     "079ab4fab9791b23727773110336e46178d4e790"
#define CARWITH_BUILDID_QTCORE   "cde8a28362f93acddb1b8b4954af8757f39a67ce"
#define CARWITH_BUILDID_LIBC     "2124e399f8e391eb48f357ec2782be1a181ce195"

/* Verified Atom 2026.2.11 ABI sizes & offsets */
#define CARWITH_VIEW_SIZE                    0x900
#define CARWITH_APPLAUNCHER_INFO_ICON_OFFSET 0x40
#define CARWITH_LIBC_DLOPEN_OFFSET           0x8d630ULL
#define CARWITH_LIBC_DLERROR_OFFSET          0x8cf40ULL
#define CARWITH_LIBC_DLSYM_OFFSET            0x8d6c0ULL

/* SteeringWheelControlsManager offsets (verified for Stage 4 readiness) */
#define CARWITH_VOLUME_TARGET_OFFSET         0x68
#define CARWITH_VOLUME_SOURCE_OFFSET         0x90
#define CARWITH_BUTTON_TOP_OFFSET            0x98
#define CARWITH_BUTTON_BOTTOM_OFFSET         0x100
#define CARWITH_BUTTON_MIDDLE_OFFSET         0x168
#define CARWITH_BUTTON_VOICE_OFFSET          0x308

#ifdef __cplusplus
namespace carwith {

struct VerifiedLibraries {
    bool qtcar = false;
    bool gui = false;
    bool uifw = false;
};

static inline bool read_phdr_build_id(const struct dl_phdr_info *info, char *hex_out, size_t out_cap) {
    if (!info || !hex_out || out_cap < 41) return false;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) &ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_NOTE) continue;
        const uint8_t *p = reinterpret_cast<const uint8_t *>(info->dlpi_addr + ph.p_vaddr);
        const uint8_t *end = p + ph.p_memsz;
        while (p + sizeof(ElfW(Nhdr)) <= end) {
            const auto *nh = reinterpret_cast<const ElfW(Nhdr) *>(p);
            size_t namesz_aligned = (nh->n_namesz + 3u) & ~3u;
            size_t descsz_aligned = (nh->n_descsz + 3u) & ~3u;
            const uint8_t *name = p + sizeof(ElfW(Nhdr));
            const uint8_t *desc = name + namesz_aligned;
            if (desc + nh->n_descsz > end) break;
            if (nh->n_type == NT_GNU_BUILD_ID && nh->n_namesz == 4 &&
                std::memcmp(name, "GNU", 4) == 0 && nh->n_descsz == 20) {
                static const char hex[] = "0123456789abcdef";
                for (size_t b = 0; b < 20; ++b) {
                    hex_out[b * 2]     = hex[(desc[b] >> 4) & 0xf];
                    hex_out[b * 2 + 1] = hex[desc[b] & 0xf];
                }
                hex_out[40] = '\0';
                return true;
            }
            p = desc + descsz_aligned;
        }
    }
    return false;
}

static inline int check_build_cb(struct dl_phdr_info *info, size_t, void *data) {
    auto *libs = static_cast<VerifiedLibraries *>(data);
    const char *name = (info->dlpi_name && info->dlpi_name[0]) ? info->dlpi_name : "QtCar";
    const char *base = std::strrchr(name, '/');
    base = base ? base + 1 : name;

    char bid[64] = {};
    if (std::strcmp(base, "QtCar") == 0) {
        if (read_phdr_build_id(info, bid, sizeof(bid)) &&
            std::strcmp(bid, CARWITH_BUILDID_QTCAR) == 0) {
            libs->qtcar = true;
        }
    } else if (std::strncmp(base, "libQtCarGUI.so", 14) == 0) {
        if (read_phdr_build_id(info, bid, sizeof(bid)) &&
            std::strcmp(bid, CARWITH_BUILDID_GUI) == 0) {
            libs->gui = true;
        }
    } else if (std::strncmp(base, "libQtCarUIFramework.so", 22) == 0) {
        if (read_phdr_build_id(info, bid, sizeof(bid)) &&
            std::strcmp(bid, CARWITH_BUILDID_UIFW) == 0) {
            libs->uifw = true;
        }
    }
    return 0;
}

static inline bool verify_qtcar_build_ids() {
    VerifiedLibraries libs{};
    dl_iterate_phdr(check_build_cb, &libs);
    if (!libs.qtcar || !libs.gui || !libs.uifw) {
        std::fprintf(stderr,
            "CarWith: FAIL-CLOSED Build ID mismatch (qtcar=%d gui=%d uifw=%d)\n",
            int(libs.qtcar), int(libs.gui), int(libs.uifw));
        return false;
    }
    return true;
}

} // namespace carwith
#endif /* __cplusplus */

#endif /* CARWITH_BUILD_H */
