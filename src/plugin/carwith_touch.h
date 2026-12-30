#ifndef CARWITH_TOUCH_H
#define CARWITH_TOUCH_H

#include "../common/carwith_protocol.h"
#include "qtcar_window.h"
#include <QtCore/QVariant>
#include <X11/Xlib.h>

enum TouchState : int { TouchDown = 1, TouchMove = 2, TouchUp = 3 };

class TouchDevice {
public:
    int findActiveTouchId();
};

/*
 * Atom 2026.2.11 libQtCarUIFramework.so.1 expects GNU libstdc++ std::function layout:
 * [0x00..0x0F] _Any_data (16 bytes)
 * [0x10]       _M_manager (non-null checked before invoke)
 * [0x18]       _M_invoker(const _Any_data*, int* id, TouchState* state, const QPoint* pt)
 */
struct LibStdCppTouchFunc {
    void *data[2];
    void *manager;
    void (*invoker)(const void *self, const int *id, const TouchState *state, const QPoint *pt);
};

extern "C" void carwith_iterate_touches_abi(
    TouchDevice *td, DisplayView *view, bool recursive, LibStdCppTouchFunc *fn)
    asm("_ZN11TouchDevice21iterateTouchesForViewEP11DisplayViewbOSt8functionIFvi10TouchStateRK6QPointEE");

extern TouchDevice *theTouchDevice;

namespace carwith {

class QtCarTouch {
    struct Finger {
        int id;
        QPoint at;
        Finger() : id(-1), at() {}
        Finger(int i, const QPoint &p) : id(i), at(p) {}
    };
    Finger fingers[2];
    Display *d = nullptr;
    Atom atom = None;
    Window target = None;
    QSize size;
    DisplayView *coordSpace_ = nullptr;
    DisplayView *activeView_ = nullptr;
    QPoint startOrigin_;
    bool allowLiveResize_ = false;
    unsigned seen = 0;

    static void dummyManager() {}

    struct IterCtx {
        QtCarTouch *self;
        bool pressed;
        unsigned current;
    };

    static void touchThunk(const void *fn_data, const int *id_ptr,
                           const TouchState *state_ptr, const QPoint *pt) {
        auto *ctx = *static_cast<IterCtx *const *>(fn_data);
        if (!ctx || !id_ptr || !state_ptr || !pt) return;
        ctx->self->onTouchSample(*id_ptr, *state_ptr, *pt, ctx->pressed, ctx->current);
    }

    void onTouchSample(int id, TouchState state, const QPoint &rawPoint, bool pressed, unsigned &current) {
        if (id < 0 || id >= 16) return;
        const QPoint originShift = (coordSpace_ && activeView_)
            ? (activeView_->relativePositionRect(coordSpace_).topLeft() - startOrigin_)
            : QPoint(0, 0);
        const QPoint point = rawPoint + originShift;
        const unsigned bit = 1u << id;
        if (state == TouchDown || state == TouchMove) current |= bit;
        for (int i = 0; i < 2; ++i) {
            auto &finger = fingers[i];
            if (finger.id != id) continue;
            if (state == TouchUp) {
                send(i, CW_TOUCH_UP, point);
                finger = Finger{};
            } else if (finger.at != point) {
                send(i, CW_TOUCH_MOVE, point);
                finger.at = point;
            }
            return;
        }
        if ((seen & bit) || !(current & bit)) return;
        /* Accept a new finger if this callback is a touch-down OR a primary finger is already active
         * (fixes 2-finger rotate dropping Finger 2 when Finger 1's dragged() fires in the same frame!). */
        const bool hasActiveFinger = (fingers[0].id >= 0 || fingers[1].id >= 0);
        if (!pressed && !hasActiveFinger) return;
        for (int i = 0; i < 2; ++i) {
            if (fingers[i].id >= 0) continue;
            fingers[i] = Finger{id, point};
            send(i, CW_TOUCH_DOWN, point);
            break;
        }
    }

    void send(int slot, int phase, const QPoint &point) {
        XEvent event{};
        auto &message = event.xclient;
        message.type = ClientMessage;
        message.window = target;
        message.message_type = atom;
        message.format = 32;
        message.data.l[0] = phase | (slot ? CW_TOUCH_SECOND : 0);
        message.data.l[1] = point.x();
        message.data.l[2] = point.y();
        message.data.l[3] = size.width();
        message.data.l[4] = size.height();
        XSendEvent(d, target, False, NoEventMask, &event);
    }

public:
    void bind(Display *connection, DisplayView *view, const char *atomName = CARWITH_TOUCH_ATOM,
              DisplayView *coordSpace = nullptr) {
        d = connection;
        coordSpace_ = coordSpace;
        atom = XInternAtom(d, atomName ? atomName : CARWITH_TOUCH_ATOM, False);
        view->setTouchBehavior(DisplayView::SingleTouch, false);
        view->setTouchGesture(PairTouches, false);
    }

    void setAllowLiveResize(bool allow) { allowLiveResize_ = allow; }

    bool enabled() const { return d && theTouchDevice; }

    void cancel() {
        if (target) {
            send(0, CW_TOUCH_CANCEL, QPoint());
            XFlush(d);
        }
        target = None;
        fingers[0] = Finger{};
        fingers[1] = Finger{};
        seen = 0;
    }

    void update(DisplayView *view, bool pressed) {
        if (!enabled() || !view) return;
        activeView_ = view;
        if (target && !allowLiveResize_ && size != view->size()) cancel();
        if (!target) {
            if (!pressed) return;
            target = XGetSelectionOwner(d, atom);
            if (!target) return;
            size = view->size();
            startOrigin_ = coordSpace_ ? view->relativePositionRect(coordSpace_).topLeft() : QPoint(0, 0);
        }

        IterCtx ctx{this, pressed, 0};
        LibStdCppTouchFunc fn{};
        fn.data[0] = &ctx;
        fn.manager = reinterpret_cast<void *>(&dummyManager);
        fn.invoker = &touchThunk;
        carwith_iterate_touches_abi(theTouchDevice, view, false, &fn);

        seen = ctx.current;
        for (int i = 0; i < 2; ++i) {
            if (fingers[i].id >= 0 && !(ctx.current & (1u << fingers[i].id))) {
                send(i, CW_TOUCH_UP, fingers[i].at);
                fingers[i] = Finger{};
            }
        }
        if (!ctx.current && fingers[0].id < 0 && fingers[1].id < 0) target = None;
        XFlush(d);
    }
};

} // namespace carwith

#endif /* CARWITH_TOUCH_H */
