#include "carwith_vaapi.h"
#include "iccoa_common.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    const char *path = (argc > 1) ? argv[1] : "/tmp/carwith-0.1.0/run/test.h264";
    iccoa_log_init(NULL, ICCOA_LOG_INFO, true);

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "Cannot open %s\n", path);
        return 1;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 4 * 1024 * 1024) {
        fclose(fp);
        fprintf(stderr, "Bad size %ld\n", sz);
        return 1;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        fclose(fp);
        free(buf);
        return 1;
    }
    fclose(fp);

    int rc = carwith_vaapi_self_test(buf, (size_t)sz);
    free(buf);
    printf("VAAPI_SMOKE_RC=%d\n", rc);
    return rc;
}
