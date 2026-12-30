#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Verified exact ABI sizes & offsets from Tesla Atom 2026.2.11 /usr/lib/libbsa.so */
typedef struct {
    char uipc_path[100];
    uint8_t pad[4];
    void (*callback)(int event, void *p_data);
} bsa_mgt_open_t;

typedef struct { uint32_t dummy; } bsa_mgt_close_t;
typedef struct { uint8_t raw[0x450]; } bsa_dm_cfg_t;
typedef struct { void (*p_cback)(int event, void *p_data); } bsa_ble_enable_t;

typedef struct {
    uint16_t len;
    uint16_t pad;
    uint8_t  uu[16];
} bsa_bt_uuid_t;

typedef struct {
    bsa_bt_uuid_t uuid;        /* +0x00 (0x14) */
    uint8_t       server_if;   /* +0x14 */
    uint8_t       pad[3];      /* +0x15..0x17 */
    void (*p_cback)(int event, void *p_data); /* +0x18 */
} bsa_ble_se_reg_t;            /* 0x20 */

typedef struct {
    uint8_t       server_if;   /* +0x00 */
    uint8_t       pad0[3];     /* +0x01..0x03 */
    bsa_bt_uuid_t service_uuid;/* +0x04 (0x14) */
    uint16_t      pad1;        /* +0x18 */
    uint16_t      num_handle;  /* +0x1a */
    uint8_t       is_primary;  /* +0x1c */
    uint8_t       pad2[3];     /* +0x1d..0x1f */
} bsa_ble_se_create_t;         /* 0x20 */

typedef struct {
    uint8_t       is_descr;    /* +0x00 */
    uint8_t       pad0;        /* +0x01 */
    uint16_t      service_id;  /* +0x02 */
    bsa_bt_uuid_t char_uuid;   /* +0x04 (0x14) */
    uint16_t      perm;        /* +0x18 */
    uint8_t       property;    /* +0x1a */
    uint8_t       pad1;        /* +0x1b */
} bsa_ble_se_addchar_t;        /* 0x1c */

typedef struct {
    uint16_t service_id;       /* +0x00 */
    uint8_t  sup_transport;    /* +0x02 */
    uint8_t  pad;              /* +0x03 */
} bsa_ble_se_start_t;          /* 0x04 */

typedef struct { uint8_t server_if; } bsa_ble_se_dereg_t;

static volatile uint16_t g_svc_id = 0;
static volatile uint16_t g_last_attr = 0;
static volatile int g_started = 0;

static void mgt_cb(int event, void *p_data) {
    (void)p_data;
    printf("[mgt_cb] event=%d\n", event);
}

static void ble_se_cb(int event, void *p_data) {
    const uint8_t *b = (const uint8_t *)p_data;
    if (!b) return;
    printf("[ble_se_cb] event=%d (0x%02x)", event, event);
    if (event == 14) { /* CREATE */
        uint8_t sif = b[0];
        uint16_t sid = (uint16_t)(b[2] | (b[3] << 8));
        uint16_t st  = (uint16_t)(b[4] | (b[5] << 8));
        printf(" CREATE sif=%u svc_id=%u st=%u\n", sif, sid, st);
        if (st == 0) g_svc_id = sid;
    } else if (event == 15) { /* ADDCHAR */
        uint8_t sif = b[0];
        uint16_t sid = (uint16_t)(b[2] | (b[3] << 8));
        uint16_t aid = (uint16_t)(b[4] | (b[5] << 8));
        uint16_t st  = (uint16_t)(b[6] | (b[7] << 8));
        printf(" ADDCHAR sif=%u svc_id=%u attr_id=0x%04x st=%u\n", sif, sid, aid, st);
        if (st == 0) g_last_attr = aid;
    } else if (event == 16) { /* START */
        uint16_t sid = (uint16_t)(b[2] | (b[3] << 8));
        uint16_t st  = (uint16_t)(b[4] | (b[5] << 8));
        printf(" START svc_id=%u st=%u\n", sid, st);
        if (st == 0) g_started = 1;
    } else if (event == 22) { /* OPEN */
        uint16_t cid = (uint16_t)(b[0x0c] | (b[0x0d] << 8));
        printf(" OPEN conn_id=%u\n", cid);
    } else if (event == 23) { /* CLOSE */
        uint16_t cid = (uint16_t)(b[0x0c] | (b[0x0d] << 8));
        printf(" CLOSE conn_id=%u\n", cid);
    } else if (event == 19) { /* WRITE */
        uint16_t cid = (uint16_t)(b[0x0c] | (b[0x0d] << 8));
        uint16_t hdl = (uint16_t)(b[0x0e] | (b[0x0f] << 8));
        uint16_t len = (uint16_t)(b[0x12] | (b[0x13] << 8));
        printf(" WRITE conn_id=%u hdl=0x%04x len=%u\n", cid, hdl, len);
    } else {
        printf("\n");
    }
}

/* 128-bit UUID in Broadcom little-endian byte order: 2abcc850-9935-4f8a-ba84-123456789100 */
static void fill_union_uuid(bsa_bt_uuid_t *u, uint8_t last_byte) {
    static const uint8_t base_le[16] = {
        0x00, 0x91, 0x78, 0x56, 0x34, 0x12, 0x84, 0xba,
        0x8a, 0x4f, 0x35, 0x99, 0x50, 0xc8, 0xbc, 0x2a
    };
    u->len = 16;
    u->pad = 0;
    memcpy(u->uu, base_le, 16);
    u->uu[0] = last_byte;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    (void)dlopen("libasound.so.2", RTLD_LAZY | RTLD_GLOBAL);
    (void)dlopen("libfdk-aac.so.2", RTLD_LAZY | RTLD_GLOBAL);
    void *h = dlopen("/usr/lib/libbsa.so", RTLD_LAZY);
    if (!h) { printf("dlopen failed: %s\n", dlerror()); return 1; }

    int (*fn_MgtOpenInit)(bsa_mgt_open_t *) = dlsym(h, "BSA_MgtOpenInit");
    int (*fn_MgtOpen)(bsa_mgt_open_t *) = dlsym(h, "BSA_MgtOpen");
    int (*fn_MgtCloseInit)(bsa_mgt_close_t *) = dlsym(h, "BSA_MgtCloseInit");
    int (*fn_MgtClose)(bsa_mgt_close_t *) = dlsym(h, "BSA_MgtClose");
    int (*fn_DmGetInit)(bsa_dm_cfg_t *) = dlsym(h, "BSA_DmGetConfigInit");
    int (*fn_DmGet)(bsa_dm_cfg_t *) = dlsym(h, "BSA_DmGetConfig");
    int (*fn_DmSetInit)(bsa_dm_cfg_t *) = dlsym(h, "BSA_DmSetConfigInit");
    int (*fn_DmSet)(bsa_dm_cfg_t *) = dlsym(h, "BSA_DmSetConfig");
    int (*fn_BleEnInit)(bsa_ble_enable_t *) = dlsym(h, "BSA_BleEnableInit");
    int (*fn_BleEn)(bsa_ble_enable_t *) = dlsym(h, "BSA_BleEnable");
    int (*fn_RegInit)(bsa_ble_se_reg_t *) = dlsym(h, "BSA_BleSeAppRegisterInit");
    int (*fn_Reg)(bsa_ble_se_reg_t *) = dlsym(h, "BSA_BleSeAppRegister");
    int (*fn_DeregInit)(bsa_ble_se_dereg_t *) = dlsym(h, "BSA_BleSeAppDeregisterInit");
    int (*fn_Dereg)(bsa_ble_se_dereg_t *) = dlsym(h, "BSA_BleSeAppDeregister");
    int (*fn_CreInit)(bsa_ble_se_create_t *) = dlsym(h, "BSA_BleSeCreateServiceInit");
    int (*fn_Cre)(bsa_ble_se_create_t *) = dlsym(h, "BSA_BleSeCreateService");
    int (*fn_AddInit)(bsa_ble_se_addchar_t *) = dlsym(h, "BSA_BleSeAddCharInit");
    int (*fn_Add)(bsa_ble_se_addchar_t *) = dlsym(h, "BSA_BleSeAddChar");
    int (*fn_StartInit)(bsa_ble_se_start_t *) = dlsym(h, "BSA_BleSeStartServiceInit");
    int (*fn_Start)(bsa_ble_se_start_t *) = dlsym(h, "BSA_BleSeStartService");

    bsa_mgt_open_t mo;
    fn_MgtOpenInit(&mo);
    snprintf(mo.uipc_path, sizeof(mo.uipc_path), "/var/run/bsa_server/");
    mo.callback = mgt_cb;
    int rc = fn_MgtOpen(&mo);
    printf("BSA_MgtOpen rc=%d\n", rc);
    if (rc != 0) return 1;

    bsa_dm_cfg_t gcfg;
    fn_DmGetInit(&gcfg);
    rc = fn_DmGet(&gcfg);
    uint8_t bd[6] = {0};
    if (rc == 0) memcpy(bd, gcfg.raw + 7, 6);
    printf("Local BT MAC=%02x:%02x:%02x:%02x:%02x:%02x\n", bd[0], bd[1], bd[2], bd[3], bd[4], bd[5]);

    bsa_ble_enable_t ben;
    fn_BleEnInit(&ben);
    rc = fn_BleEn(&ben);
    printf("BSA_BleEnable rc=%d\n", rc);

    bsa_ble_se_reg_t reg;
    fn_RegInit(&reg);
    reg.uuid.len = 2;
    reg.uuid.uu[0] = 0xfb; reg.uuid.uu[1] = 0xfc; /* 0xFCFB */
    reg.p_cback = ble_se_cb;
    rc = fn_Reg(&reg);
    printf("BSA_BleSeAppRegister rc=%d server_if=%u\n", rc, reg.server_if);
    if (rc != 0) goto cleanup;

    bsa_ble_se_create_t cre;
    fn_CreInit(&cre);
    cre.server_if = reg.server_if;
    fill_union_uuid(&cre.service_uuid, 0x00);
    cre.num_handle = 10;
    cre.is_primary = 1;
    rc = fn_Cre(&cre);
    printf("BSA_BleSeCreateService rc=%d\n", rc);
    for (int i = 0; i < 20 && g_svc_id == 0; i++) usleep(50000);
    if (g_svc_id == 0) { printf("Timeout waiting CREATE_EVT\n"); goto dereg; }

    /* Add RX char (...9101): Write | WriteNoRsp */
    bsa_ble_se_addchar_t ac;
    fn_AddInit(&ac);
    ac.is_descr = 0;
    ac.service_id = g_svc_id;
    fill_union_uuid(&ac.char_uuid, 0x01);
    ac.perm = 0x0011;     /* READ | WRITE */
    ac.property = 0x0c;   /* WRITE_NR (0x04) | WRITE (0x08) */
    g_last_attr = 0;
    rc = fn_Add(&ac);
    for (int i = 0; i < 20 && g_last_attr == 0; i++) usleep(50000);
    printf("AddChar RX rc=%d attr=0x%04x\n", rc, g_last_attr);

    /* Add TX char (...9102): Read | Notify */
    fn_AddInit(&ac);
    ac.is_descr = 0;
    ac.service_id = g_svc_id;
    fill_union_uuid(&ac.char_uuid, 0x02);
    ac.perm = 0x0011;     /* READ | WRITE */
    ac.property = 0x12;   /* READ (0x02) | NOTIFY (0x10) */
    g_last_attr = 0;
    rc = fn_Add(&ac);
    for (int i = 0; i < 20 && g_last_attr == 0; i++) usleep(50000);
    printf("AddChar TX rc=%d attr=0x%04x\n", rc, g_last_attr);

    /* Add CCCD (0x2902) */
    fn_AddInit(&ac);
    ac.is_descr = 1;
    ac.service_id = g_svc_id;
    ac.char_uuid.len = 2;
    ac.char_uuid.uu[0] = 0x02; ac.char_uuid.uu[1] = 0x29;
    ac.perm = 0x0011;
    g_last_attr = 0;
    rc = fn_Add(&ac);
    for (int i = 0; i < 20 && g_last_attr == 0; i++) usleep(50000);
    printf("AddChar CCCD rc=%d attr=0x%04x\n", rc, g_last_attr);

    /* Start service */
    bsa_ble_se_start_t st;
    fn_StartInit(&st);
    st.service_id = g_svc_id;
    st.sup_transport = 0; /* LE */
    rc = fn_Start(&st);
    for (int i = 0; i < 20 && !g_started; i++) usleep(50000);
    printf("BSA_BleSeStartService rc=%d started=%d\n", rc, g_started);

    /* Configure ICCOA 0xFCFB + ServiceData 0x0001 ADV + enable BLE visibility */
    bsa_dm_cfg_t scfg;
    fn_DmSetInit(&scfg);
    *(uint32_t *)(scfg.raw + 0x000) = 0x00008000u; /* BSA_DM_CONFIG_BLE_ADV_DATA_MASK */
    scfg.raw[0x004] = 1;
    /* adv_data_mask: FLAGS(0x04) | 16BIT_SERVICE(0x40) | SERVICE_DATA(0x400) */
    *(uint32_t *)(scfg.raw + 0x244) = 0x00000444u;
    scfg.raw[0x24a] = 1;                           /* num_service = 1 */
    *(uint16_t *)(scfg.raw + 0x24c) = 0xFCFBu;     /* uuid_val[0] = 0xFCFB */
    scfg.raw[0x258] = 16;                          /* service_data_len = 16 */
    *(uint16_t *)(scfg.raw + 0x25c) = 2;           /* service_data_uuid.len = 2 */
    *(uint16_t *)(scfg.raw + 0x260) = 0x0001u;     /* service_data_uuid.uu16 = 0x0001 */
    uint8_t *sd = scfg.raw + 0x270;
    sd[0] = 1; sd[1] = 5; sd[2] = 1;               /* major=1, minor=5, serial=1 */
    memcpy(sd + 3, bd, 6);                         /* car_id = BT MAC */
    sd[15] = (uint8_t)(-60);                       /* rssiThreshold = -60 dBm */
    scfg.raw[0x28f] = 0x06;                        /* Flags = LE General Disc | BR/EDR Not Supp */
    scfg.raw[0x40d] = 0;                           /* is_scan_rsp = 0 */
    rc = fn_DmSet(&scfg);
    printf("BSA_DmSetConfig(ADV) rc=%d\n", rc);

    /* Enable BLE discoverable + connectable */
    fn_DmSetInit(&scfg);
    *(uint32_t *)(scfg.raw + 0x000) = 0x00002000u; /* BSA_DM_CONFIG_BLE_VISIBILITY_MASK */
    scfg.raw[0x004] = 1;
    scfg.raw[0x209] = 1; /* ble_discoverable = 1 */
    scfg.raw[0x20a] = 1; /* ble_connectable  = 1 */
    rc = fn_DmSet(&scfg);
    printf("BSA_DmSetConfig(VIS=1,1) rc=%d -> advertising 3s...\n", rc);
    sleep(3);

    /* Restore BLE discoverable=0 */
    fn_DmSetInit(&scfg);
    *(uint32_t *)(scfg.raw + 0x000) = 0x00002000u;
    scfg.raw[0x004] = 1;
    scfg.raw[0x209] = 0;
    scfg.raw[0x20a] = 1;
    (void)fn_DmSet(&scfg);

dereg:
    {
        bsa_ble_se_dereg_t dr;
        fn_DeregInit(&dr);
        dr.server_if = reg.server_if;
        rc = fn_Dereg(&dr);
        printf("BSA_BleSeAppDeregister rc=%d\n", rc);
    }
cleanup:
    {
        bsa_mgt_close_t mc;
        fn_MgtCloseInit(&mc);
        rc = fn_MgtClose(&mc);
        printf("BSA_MgtClose rc=%d\n", rc);
    }
    usleep(100000);
    return 0;
}
