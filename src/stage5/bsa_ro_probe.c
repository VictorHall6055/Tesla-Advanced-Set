#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    char uipc_path[100];
    uint8_t pad[4];
    void (*callback)(int event, void *p_data);
} tBSA_MGT_OPEN_RAW;

typedef struct {
    uint32_t dummy;
} tBSA_MGT_CLOSE_RAW;

typedef struct {
    uint8_t raw[0x450];
} tBSA_DM_GET_CONFIG_RAW;

static void mgt_cb(int event, void *p_data) {
    (void)p_data;
    printf("[bsa_ro_probe] mgt_cb event=%d\n", event);
    fflush(stdout);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    (void)dlopen("libasound.so.2", RTLD_LAZY | RTLD_GLOBAL);
    (void)dlopen("libfdk-aac.so.2", RTLD_LAZY | RTLD_GLOBAL);
    void *h = dlopen("/usr/lib/libbsa.so", RTLD_LAZY);
    if (!h) { printf("dlopen failed: %s\n", dlerror()); return 1; }
    int (*fn_MgtOpenInit)(tBSA_MGT_OPEN_RAW *) = dlsym(h, "BSA_MgtOpenInit");
    int (*fn_MgtOpen)(tBSA_MGT_OPEN_RAW *) = dlsym(h, "BSA_MgtOpen");
    int (*fn_MgtCloseInit)(tBSA_MGT_CLOSE_RAW *) = dlsym(h, "BSA_MgtCloseInit");
    int (*fn_MgtClose)(tBSA_MGT_CLOSE_RAW *) = dlsym(h, "BSA_MgtClose");
    int (*fn_DmGetConfigInit)(tBSA_DM_GET_CONFIG_RAW *) = dlsym(h, "BSA_DmGetConfigInit");
    int (*fn_DmGetConfig)(tBSA_DM_GET_CONFIG_RAW *) = dlsym(h, "BSA_DmGetConfig");
    if (!fn_MgtOpenInit || !fn_MgtOpen || !fn_MgtCloseInit || !fn_MgtClose || !fn_DmGetConfigInit || !fn_DmGetConfig) {
        printf("dlsym missing\n"); return 1;
    }

    tBSA_MGT_OPEN_RAW mopen;
    memset(&mopen, 0, sizeof(mopen));
    int rc = fn_MgtOpenInit(&mopen);
    printf("BSA_MgtOpenInit rc=%d (sizeof=%zu)\n", rc, sizeof(mopen));
    snprintf(mopen.uipc_path, sizeof(mopen.uipc_path), "/var/run/bsa_server/");
    mopen.callback = mgt_cb;

    printf("Calling BSA_MgtOpen...\n");
    rc = fn_MgtOpen(&mopen);
    printf("BSA_MgtOpen rc=%d\n", rc);
    if (rc != 0) return 1;

    tBSA_DM_GET_CONFIG_RAW cfg;
    memset(&cfg, 0, sizeof(cfg));
    rc = fn_DmGetConfigInit(&cfg);
    printf("BSA_DmGetConfigInit rc=%d\n", rc);
    printf("Calling BSA_DmGetConfig...\n");
    rc = fn_DmGetConfig(&cfg);
    printf("BSA_DmGetConfig rc=%d\n", rc);
    if (rc == 0) {
        for (int off = 0; off < 0x160; off += 16) {
            int nz = 0;
            for (int j = 0; j < 16; j++) if (cfg.raw[off + j]) nz = 1;
            if (!nz) continue;
            printf("  +%03x:", off);
            for (int j = 0; j < 16; j++) printf(" %02x", cfg.raw[off + j]);
            printf("  |");
            for (int j = 0; j < 16; j++) {
                uint8_t c = cfg.raw[off + j];
                printf("%c", (c >= 0x20 && c < 0x7f) ? c : '.');
            }
            printf("|\n");
        }
    }

    tBSA_MGT_CLOSE_RAW mclose;
    fn_MgtCloseInit(&mclose);
    printf("Calling BSA_MgtClose...\n");
    rc = fn_MgtClose(&mclose);
    printf("BSA_MgtClose rc=%d\n", rc);
    usleep(100000);
    return 0;
}
