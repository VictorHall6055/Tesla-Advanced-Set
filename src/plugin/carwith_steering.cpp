/*
 * Fail-closed SteeringWheelControlsManager interception for Atom 2026.2.11.
 * Verifies exact GNU C++ vtable pointer of embedded SteeringWheelButtonListener
 * members at offsets 0x98 (Top), 0x100 (Bottom), 0x168 (Middle) and exact meta
 * method indices before routing Left-wheel Prev/Next/PlayPause to CarWith.
 * Never steals native Phone Call or Cruise/Voice controls, and restores all
 * factory signal-slot connections deterministically on deactivate/uninstall.
 */
#include "carwith_steering.h"
#include "../common/carwith_build.h"
#include "../stage4/carwith_ipc.h"
#include "carwith_values.h"

#include <QtCore/QMetaMethod>
#include <QtCore/QPointer>
#include <cstdint>
#include <cstdio>
#include <dlfcn.h>

class SteeringWheelControlsManager {
public:
    static SteeringWheelControlsManager *instance();
};

namespace carwith {
namespace {

class SteeringBridge final : public QObject {
    WheelKeyCallback cb_ = nullptr;
    void *ctx_ = nullptr;

    QPointer<QObject> mgr_;
    QPointer<QObject> btnTop_;
    QPointer<QObject> btnBot_;
    QPointer<QObject> btnMid_;

    int sigReleased_ = -1;
    int sigHeld_ = -1;
    int mPrev_ = -1;
    int mFavPrev_ = -1;
    int mNext_ = -1;
    int mFavNext_ = -1;
    int mPlayPause_ = -1;

    bool verified_ = false;
    bool captured_ = false;

    static void *expectedButtonVptr() {
        const uintptr_t sym = reinterpret_cast<uintptr_t>(
            dlsym(RTLD_DEFAULT, "_ZTV27SteeringWheelButtonListener"));
        /* Itanium C++ ABI: primary vtable pointer points 2 words past _ZTV symbol */
        return sym ? reinterpret_cast<void *>(sym + 2u * sizeof(void *)) : nullptr;
    }

    static QObject *verifiedButtonAt(QObject *mgr, size_t offset, void *vptr) {
        if (!mgr || !vptr) return nullptr;
        void *raw = reinterpret_cast<char *>(mgr) + offset;
        void *actual = *reinterpret_cast<void **>(raw);
        if (actual != vptr) return nullptr;
        QObject *obj = reinterpret_cast<QObject *>(raw);
        if (!obj->metaObject() || obj->metaObject()->indexOfSignal("released()") < 0) return nullptr;
        return obj;
    }

    bool verifyHostSymbols() {
        if (verified_) {
            return mgr_ && btnTop_ && btnBot_ && btnMid_;
        }
        SteeringWheelControlsManager *inst = SteeringWheelControlsManager::instance();
        QObject *mgr = reinterpret_cast<QObject *>(inst);
        if (!mgr || !mgr->metaObject() || !mgr->inherits("SteeringWheelControlsManager")) {
            return false;
        }
        void *vptr = expectedButtonVptr();
        QObject *top = verifiedButtonAt(mgr, CARWITH_BUTTON_TOP_OFFSET, vptr);
        QObject *bot = verifiedButtonAt(mgr, CARWITH_BUTTON_BOTTOM_OFFSET, vptr);
        QObject *mid = verifiedButtonAt(mgr, CARWITH_BUTTON_MIDDLE_OFFSET, vptr);
        if (!top || !bot || !mid) {
            std::fputs("CarWith: FAIL-CLOSED steering button vptr/offset verification failed\n", stderr);
            return false;
        }

        const QMetaObject *mmo = mgr->metaObject();
        mPrev_      = mmo->indexOfMethod("mediaTrackPrev()");
        mFavPrev_   = mmo->indexOfMethod("mediaFavoritePrev()");
        mNext_      = mmo->indexOfMethod("mediaTrackNext()");
        mFavNext_   = mmo->indexOfMethod("mediaFavoriteNext()");
        mPlayPause_ = mmo->indexOfMethod("mediaPlayPause()");
        sigReleased_ = top->metaObject()->indexOfSignal("released()");
        sigHeld_     = top->metaObject()->indexOfSignal("held()");

        if (mPrev_ < 0 || mNext_ < 0 || mPlayPause_ < 0 || sigReleased_ < 0) {
            std::fputs("CarWith: FAIL-CLOSED SteeringWheelControlsManager meta method check failed\n", stderr);
            return false;
        }

        mgr_    = mgr;
        btnTop_ = top;
        btnBot_ = bot;
        btnMid_ = mid;
        verified_ = true;
        std::fputs("CarWith: verified SteeringWheelControlsManager & Left Wheel offsets cleanly\n", stderr);
        return true;
    }

    void toggleFactoryConnections(bool connectBack) {
        if (!mgr_ || !btnTop_ || !btnBot_ || !btnMid_) return;
        const int base = QObject::staticMetaObject.methodCount();
        QObject *btns[3] = {btnTop_, btnBot_, btnMid_};

        if (!connectBack) {
            QMetaObject::disconnect(btnTop_, sigReleased_, mgr_, mPrev_);
            if (sigHeld_ >= 0 && mFavPrev_ >= 0) QMetaObject::disconnect(btnTop_, sigHeld_, mgr_, mFavPrev_);
            QMetaObject::disconnect(btnBot_, sigReleased_, mgr_, mNext_);
            if (sigHeld_ >= 0 && mFavNext_ >= 0) QMetaObject::disconnect(btnBot_, sigHeld_, mgr_, mFavNext_);
            QMetaObject::disconnect(btnMid_, sigReleased_, mgr_, mPlayPause_);

            for (int i = 0; i < 3; ++i) {
                const int s = btns[i]->metaObject()->indexOfSignal("released()");
                if (s >= 0) QMetaObject::connect(btns[i], s, this, base + i, Qt::DirectConnection, nullptr);
            }
        } else {
            for (int i = 0; i < 3; ++i) {
                const int s = btns[i]->metaObject()->indexOfSignal("released()");
                if (s >= 0) QMetaObject::disconnect(btns[i], s, this, base + i);
            }
            const auto uniq = static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::UniqueConnection);
            QMetaObject::connect(btnTop_, sigReleased_, mgr_, mPrev_, uniq, nullptr);
            if (sigHeld_ >= 0 && mFavPrev_ >= 0) QMetaObject::connect(btnTop_, sigHeld_, mgr_, mFavPrev_, uniq, nullptr);
            QMetaObject::connect(btnBot_, sigReleased_, mgr_, mNext_, uniq, nullptr);
            if (sigHeld_ >= 0 && mFavNext_ >= 0) QMetaObject::connect(btnBot_, sigHeld_, mgr_, mFavNext_, uniq, nullptr);
            QMetaObject::connect(btnMid_, sigReleased_, mgr_, mPlayPause_, uniq, nullptr);
        }
    }

    int qt_metacall(QMetaObject::Call call, int id, void **args) override {
        id = QObject::qt_metacall(call, id, args);
        if (id < 0 || call != QMetaObject::InvokeMetaMethod) return id;
        if (captured_ && cb_ && id >= 0 && id < 3) {
            static const int keys[3] = {CW_KEY_PREV, CW_KEY_NEXT, CW_KEY_PLAY_PAUSE};
            cb_(ctx_, keys[id], CW_KEY_ACT_CLICK, 0);
        }
        return id - 3;
    }

public:
    SteeringBridge(QObject *parent, WheelKeyCallback cb, void *ctx)
        : QObject(parent), cb_(cb), ctx_(ctx) {}

    ~SteeringBridge() override {
        setActive(false);
    }

    void setActive(bool want) {
        if (want && readQtCarBool("GUI_phoneCallActive", false)) {
            want = false; /* Native OEM phone call always owns steering wheel */
        }
        if (want) {
            if (captured_) {
                if (!mgr_ || !btnTop_ || !btnBot_ || !btnMid_) {
                    captured_ = false;
                }
                return;
            }
            if (!verifyHostSymbols()) return;
            toggleFactoryConnections(false);
            captured_ = true;
            std::fputs("CarWith: captured Left Wheel media buttons\n", stderr);
        } else if (captured_) {
            toggleFactoryConnections(true);
            captured_ = false;
            std::fputs("CarWith: restored factory Left Wheel media buttons\n", stderr);
        }
    }
};

} // namespace

QObject *installSteeringBridge(QObject *parent, WheelKeyCallback cb, void *ctx) {
    return (parent && cb) ? new SteeringBridge(parent, cb, ctx) : nullptr;
}

void setSteeringBridgeActive(QObject *bridge, bool active) {
    if (!bridge) return;
    static_cast<SteeringBridge *>(bridge)->setActive(active);
}

} // namespace carwith
