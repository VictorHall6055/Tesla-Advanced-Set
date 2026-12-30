#include "carwith_alsa.h"
#include "iccoa_common.h"
#include <stdio.h>

int main(int argc, char **argv) {
    const char *dev = (argc > 1) ? argv[1] : "app_out_chromium";
    int rc = carwith_alsa_self_test(dev);
    printf("ALSA_SMOKE_RC=%d\n", rc);
    return rc;
}
