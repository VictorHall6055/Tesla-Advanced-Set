/*
 * carwith-ctl — minimal X11 status/control/cleanup/screenshot CLI for Stage 3.
 * Replaces missing xprop/xwd on car; links only against system libX11 + libc.
 */
#define _POSIX_C_SOURCE 200809L
#include "../common/carwith_build.h"
#include "../common/carwith_protocol.h"
#include "../stage4/carwith_ipc.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int read_cardinals(Display *d, Window root, const char *name, unsigned long *out, unsigned long cap) {
    Atom a = XInternAtom(d, name, True);
    if (a == None) return 0;
    Atom type = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    int got = 0;
    if (XGetWindowProperty(d, root, a, 0, (long)cap, False, XA_CARDINAL,
                           &type, &fmt, &n, &extra, &data) == Success &&
        data && type == XA_CARDINAL && fmt == 32) {
        got = (int)(n < cap ? n : cap);
        const unsigned long *vals = (const unsigned long *)data;
        for (int i = 0; i < got; ++i) out[i] = vals[i];
    }
    if (data) XFree(data);
    return got;
}

static void print_str_atom(Display *d, Window root, const char *name) {
    Atom a = XInternAtom(d, name, True);
    if (a == None) {
        printf("%s=<unset>\n", name);
        return;
    }
    Atom type = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(d, root, a, 0, 64, False, AnyPropertyType,
                           &type, &fmt, &n, &extra, &data) == Success && data) {
        printf("%s=%.*s\n", name, (int)n, (const char *)data);
    } else {
        printf("%s=<empty>\n", name);
    }
    if (data) XFree(data);
}

static int cmd_status(Display *d, Window root) {
    print_str_atom(d, root, CARWITH_SCHED_ATOM);

    unsigned long layout[6] = {0};
    int nl = read_cardinals(d, root, CARWITH_LAYOUT_ATOM, layout, 6);
    if (nl >= 6) {
        printf("%s=w:%lu h:%lu flags:0x%lx gear:%lu day:%lu yields:%lu\n",
               CARWITH_LAYOUT_ATOM, layout[0], layout[1], layout[2], layout[3], layout[4], layout[5]);
    } else {
        printf("%s=<unset>\n", CARWITH_LAYOUT_ATOM);
    }

    unsigned long diag[4] = {0};
    int nd = read_cardinals(d, root, CARWITH_DIAG_ATOM, diag, 4);
    if (nd >= 4) {
        printf("%s=abi_ok:%lu yields:%lu restores:%lu countdown:%lu\n",
               CARWITH_DIAG_ATOM, diag[0], diag[1], diag[2], diag[3]);
    } else {
        printf("%s=<unset>\n", CARWITH_DIAG_ATOM);
    }

    unsigned long rst[3] = {0};
    int nr = read_cardinals(d, root, CARWITH_RESTORE_ATOM, rst, 3);
    if (nr >= 3) {
        printf("%s=auto:%lu delay:%lu remember:%lu\n",
               CARWITH_RESTORE_ATOM, rst[0], rst[1], rst[2]);
    } else {
        printf("%s=<unset>\n", CARWITH_RESTORE_ATOM);
    }

    unsigned long ll[1] = {0};
    int nll = read_cardinals(d, root, CARWITH_LAST_LAYOUT_ATOM, ll, 1);
    if (nll >= 1) {
        printf("%s=%lu\n", CARWITH_LAST_LAYOUT_ATOM, ll[0]);
    } else {
        printf("%s=<unset>\n", CARWITH_LAST_LAYOUT_ATOM);
    }

    unsigned long ls[4] = {0};
    int nls = read_cardinals(d, root, CARWITH_LINK_STAT_ATOM, ls, 4);
    if (nls >= 4) {
        printf("%s=state:%lu dec:%lux%lu fps:%lu\n",
               CARWITH_LINK_STAT_ATOM, ls[0], ls[1], ls[2], ls[3]);
    } else {
        printf("%s=<unset>\n", CARWITH_LINK_STAT_ATOM);
    }
    print_str_atom(d, root, CARWITH_LINK_PEER_ATOM);

    unsigned long sf[6] = {0};
    int nsf = read_cardinals(d, root, CARWITH_SURFACE_ATOM, sf, 6);
    if (nls >= 0 && nsf >= 6) {
        printf("%s=win:0x%lx pix:0x%lx %lux%lu view:%lux%lu\n",
               CARWITH_SURFACE_ATOM, sf[0], sf[1], sf[2], sf[3], sf[4], sf[5]);
    }

    Atom touch = XInternAtom(d, CARWITH_TOUCH_ATOM, True);
    Window owner = (touch != None) ? XGetSelectionOwner(d, touch) : None;
    printf("%s_owner=0x%lx\n", CARWITH_TOUCH_ATOM, (unsigned long)owner);
    if (owner != None) {
        XWindowAttributes a;
        char *nm = NULL;
        if (XGetWindowAttributes(d, owner, &a)) {
            XFetchName(d, owner, &nm);
            printf("view_win=0x%lx name='%s' geom=%dx%d+%d+%d mapped=%d override=%d\n",
                   (unsigned long)owner, nm ? nm : "",
                   a.width, a.height, a.x, a.y, a.map_state == IsViewable, a.override_redirect);
            if (nm) XFree(nm);
        }
    }
    return 0;
}

static int cmd_req(Display *d, Window root, const char *arg) {
    unsigned long code = CW_REQ_NONE;
    if (strcmp(arg, "open") == 0) code = CW_REQ_OPEN;
    else if (strcmp(arg, "dismiss") == 0) code = CW_REQ_DISMISS;
    else if (strcmp(arg, "full") == 0) code = CW_REQ_FULLSCREEN;
    else if (strcmp(arg, "split") == 0) code = CW_REQ_SPLIT;
    else if (strcmp(arg, "toggle") == 0) code = CW_REQ_TOGGLE_SIZE;
    else if (strcmp(arg, "uninstall") == 0) code = CW_REQ_UNINSTALL;
    else {
        fprintf(stderr, "Unknown request: %s\n", arg);
        return 2;
    }
    Atom a = XInternAtom(d, CARWITH_REQUEST_ATOM, False);
    XChangeProperty(d, root, a, XA_CARDINAL, 32, PropModeReplace,
                    (const unsigned char *)&code, 1);
    XFlush(d);
    printf("sent %s=%lu (%s)\n", CARWITH_REQUEST_ATOM, code, arg);
    return 0;
}

static int cmd_clean(Display *d, Window root) {
    const char *atoms[] = {
        CARWITH_LAYOUT_ATOM, CARWITH_REQUEST_ATOM, CARWITH_LAST_LAYOUT_ATOM,
        CARWITH_RESTORE_ATOM, CARWITH_DIAG_ATOM, CARWITH_SCHED_ATOM,
        CARWITH_SURFACE_ATOM, CARWITH_LINK_STAT_ATOM, CARWITH_LINK_PEER_ATOM,
        CARWITH_WHEEL_ATOM
    };
    for (size_t i = 0; i < sizeof(atoms) / sizeof(atoms[0]); ++i) {
        Atom a = XInternAtom(d, atoms[i], True);
        if (a != None) XDeleteProperty(d, root, a);
    }
    XFlush(d);
    printf("cleaned _CARWITH_*_V1 root properties\n");
    return 0;
}

static int cmd_shot(Display *d, Window root, const char *out_path, const char *mode) {
    Window target = root;
    int w = DisplayWidth(d, DefaultScreen(d));
    int h = DisplayHeight(d, DefaultScreen(d));
    if (mode && strcmp(mode, "pix") == 0) {
        unsigned long sf[6] = {0};
        if (read_cardinals(d, root, CARWITH_SURFACE_ATOM, sf, 6) < 4 || sf[1] == 0) {
            fprintf(stderr, "no _CARWITH_SURFACE_V1 pixmap found\n");
            return 1;
        }
        target = (Window)sf[1];
        w = (int)sf[2];
        h = (int)sf[3];
    } else if (mode && strcmp(mode, "view") == 0) {
        unsigned long ls[4] = {0};
    int nls = read_cardinals(d, root, CARWITH_LINK_STAT_ATOM, ls, 4);
    if (nls >= 4) {
        printf("%s=state:%lu dec:%lux%lu fps:%lu\n",
               CARWITH_LINK_STAT_ATOM, ls[0], ls[1], ls[2], ls[3]);
    } else {
        printf("%s=<unset>\n", CARWITH_LINK_STAT_ATOM);
    }
    print_str_atom(d, root, CARWITH_LINK_PEER_ATOM);

    unsigned long sf[6] = {0};
    int nsf = read_cardinals(d, root, CARWITH_SURFACE_ATOM, sf, 6);
    if (nls >= 0 && nsf >= 6) {
        printf("%s=win:0x%lx pix:0x%lx %lux%lu view:%lux%lu\n",
               CARWITH_SURFACE_ATOM, sf[0], sf[1], sf[2], sf[3], sf[4], sf[5]);
    }

    Atom touch = XInternAtom(d, CARWITH_TOUCH_ATOM, True);
        Window owner = (touch != None) ? XGetSelectionOwner(d, touch) : None;
        if (owner == None) {
            fprintf(stderr, "no CarWithView selection owner found\n");
            return 1;
        }
        XWindowAttributes a;
        if (!XGetWindowAttributes(d, owner, &a)) return 1;
        target = owner;
        w = a.width;
        h = a.height;
    }
    XImage *img = XGetImage(d, target, 0, 0, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
    if (!img) {
        fprintf(stderr, "XGetImage failed (%dx%d)\n", w, h);
        return 1;
    }
    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        perror("fopen");
        XDestroyImage(img);
        return 1;
    }
    fprintf(fp, "P6\n%d %d\n255\n", w, h);
    unsigned char *row = (unsigned char *)malloc((size_t)w * 3);
    if (!row) { fclose(fp); XDestroyImage(img); return 1; }
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            unsigned long px = XGetPixel(img, x, y);
            row[x * 3 + 0] = (unsigned char)((px >> 16) & 0xff);
            row[x * 3 + 1] = (unsigned char)((px >> 8) & 0xff);
            row[x * 3 + 2] = (unsigned char)(px & 0xff);
        }
        fwrite(row, 1, (size_t)w * 3, fp);
    }
    free(row);
    fclose(fp);
    XDestroyImage(img);
    printf("wrote %s (%dx%d)\n", out_path, w, h);
    return 0;
}

static int cmd_touch(Display *d, int x, int y) {
    Atom touch = XInternAtom(d, CARWITH_TOUCH_ATOM, True);
    Window owner = (touch != None) ? XGetSelectionOwner(d, touch) : None;
    if (owner == None) {
        fprintf(stderr, "no CarWithView selection owner found\n");
        return 1;
    }
    long phases[2] = { CW_TOUCH_DOWN, CW_TOUCH_UP };
    for (int i = 0; i < 2; ++i) {
        XEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.xclient.type = ClientMessage;
        ev.xclient.window = owner;
        ev.xclient.message_type = touch;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = phases[i];
        ev.xclient.data.l[1] = x;
        ev.xclient.data.l[2] = y;
        XSendEvent(d, owner, False, NoEventMask, &ev);
        XFlush(d);
        if (i == 0) {
            struct timespec ts = { 0, 40000000L };
            nanosleep(&ts, NULL);
        }
    }
    printf("sent _CARWITH_TOUCH_V1 tap (%d, %d) to 0x%lx\n", x, y, (unsigned long)owner);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <status|req <op>|clean-atoms|shot <ppm> [root|view]|touch <x> <y>>\n", argv[0]);
        return 2;
    }
    if (!getenv("DISPLAY")) setenv("DISPLAY", ":0.0", 0);
    Display *d = XOpenDisplay(NULL);
    if (!d) {
        fprintf(stderr, "XOpenDisplay failed\n");
        return 1;
    }
    Window root = DefaultRootWindow(d);
    int rc = 2;
    if (strcmp(argv[1], "status") == 0) {
        rc = cmd_status(d, root);
    } else if (strcmp(argv[1], "req") == 0 && argc >= 3) {
        rc = cmd_req(d, root, argv[2]);
    } else if (strcmp(argv[1], "clean-atoms") == 0) {
        rc = cmd_clean(d, root);
    } else if (strcmp(argv[1], "shot") == 0 && argc >= 3) {
        rc = cmd_shot(d, root, argv[2], argc >= 4 ? argv[3] : "root");
    } else if (strcmp(argv[1], "touch") == 0 && argc >= 4) {
        rc = cmd_touch(d, atoi(argv[2]), atoi(argv[3]));
    }
    XCloseDisplay(d);
    return rc;
}
