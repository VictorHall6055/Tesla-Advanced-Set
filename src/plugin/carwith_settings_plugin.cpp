/*
 * libCarWithSettings.so — Standalone native '高级设置' AppView plugin for Atom 2026.2.11.
 * Strictly fail-closed on GNU Build IDs and ExternalInteractiveView ABI size (0x900).
 * Hosts X11 window 'CarWithSettingsView' served by carwith-view with native QtCarTouch.
 */
#include <QtCore/QBasicTimer>
#include <QtCore/QCoreApplication>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <cstdio>

#include "../common/carwith_build.h"
#include "../common/carwith_protocol.h"
#include "carwith_touch.h"
#include "carwith_values.h"
#include "qtcar_window.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>

class ViewBuffer {
public:
    enum TextureCoordinates : int { TopLeft = 0 };
};

class ExternalDisplayView : public DisplayView {
public:
    enum CompositeMode : int {};
    void setCompositeMode(CompositeMode);
    void setTextureCoordinates(ViewBuffer::TextureCoordinates);
    void setAlwaysUpdateTexture(bool);
    void forceListenXDamageEvent(bool);
};

class ExternalInteractiveView : public ExternalDisplayView {
    alignas(8) unsigned char storage[CARWITH_VIEW_SIZE];
public:
    ExternalInteractiveView(DisplayView *, const QString &, bool);
    ~ExternalInteractiveView();
};

static_assert(sizeof(ExternalInteractiveView) == CARWITH_VIEW_SIZE,
              "ExternalInteractiveView ABI size mismatch (expected 0x900 for Atom 2026.2.11)");

class AppView;
class AppViewManagerCoriander {
public:
    AppView *appByName(const QString &);
    AppView *activeApp();
};
extern AppViewManagerCoriander *theAppViewManager;

namespace carwith {
namespace {

class SettingsTouchController final : public QObject {
    const QString name_ = QString::fromUtf8(CARWITH_SETTINGS_APP_NAME);
    QPointer<QObject> window_;
    QPointer<QObject> contentObj_;
    DisplayView *contentView_ = nullptr;
    QtCarTouch touch_;
    Display *d_ = nullptr;
    Atom atomLayout_ = None;
    QBasicTimer poll_;
    int lastW_ = 0, lastH_ = 0, lastAct_ = -1, lastDay_ = -1;

    bool observe(QObject *obj, const char *sig, int slot) {
        if (!obj) return false;
        const int idx = obj->metaObject()->indexOfSignal(sig);
        return idx >= 0 && QMetaObject::connect(
            obj, idx, this, QObject::staticMetaObject.methodCount() + slot,
            Qt::DirectConnection, nullptr);
    }

    void publish() {
        if (!d_ || atomLayout_ == None || !contentView_) return;
        const QSize sz = contentView_->size();
        const int w = sz.width() > 0 ? sz.width() : 1180;
        const int h = sz.height() > 0 ? sz.height() : 1020;
        AppView *act = theAppViewManager ? theAppViewManager->activeApp() : nullptr;
        AppView *mine = theAppViewManager ? theAppViewManager->appByName(name_) : nullptr;
        const int isAct = (act && mine && act == mine) ? 1 : 0;
        const int day = readQtCarBool("GUI_dayMode", true) ? 1 : 0;
        if (w != lastW_ || h != lastH_ || isAct != lastAct_ || day != lastDay_) {
            unsigned long vals[4] = {
                static_cast<unsigned long>(w),
                static_cast<unsigned long>(h),
                static_cast<unsigned long>(isAct),
                static_cast<unsigned long>(day)
            };
            XChangeProperty(d_, DefaultRootWindow(d_), atomLayout_, XA_CARDINAL, 32,
                            PropModeReplace, reinterpret_cast<const unsigned char *>(vals), 4);
            XFlush(d_);
            lastW_ = w; lastH_ = h; lastAct_ = isAct; lastDay_ = day;
        }
    }

    int qt_metacall(QMetaObject::Call call, int id, void **args) override {
        id = QObject::qt_metacall(call, id, args);
        if (id < 0 || call != QMetaObject::InvokeMetaMethod) return id;
        if (id == 0 || id == 1) {
            if (contentObj_ && contentView_) touch_.update(contentView_, id == 0);
        } else if (id == 2) {
            touch_.cancel();
        }
        return id - 3;
    }

    void timerEvent(QTimerEvent *) override {
        if (!window_ || !contentObj_ || QCoreApplication::closingDown()) {
            deleteLater();
            return;
        }
        publish();
    }

public:
    SettingsTouchController(AppWindow *win, DisplayView *view)
        : QObject(reinterpret_cast<QObject *>(view)),
          window_(reinterpret_cast<QObject *>(win)),
          contentObj_(reinterpret_cast<QObject *>(view)),
          contentView_(view) {
        d_ = XOpenDisplay(nullptr);
        if (d_) {
            atomLayout_ = XInternAtom(d_, CARWITH_SETTINGS_LAYOUT_ATOM, False);
            if (contentObj_ &&
                observe(contentObj_, "touched(DisplayView*,QPoint)", 0) &&
                observe(contentObj_, "dragged(DisplayView*,QSize)", 1) &&
                observe(contentObj_, "released(DisplayView*)", 1) &&
                observe(contentObj_, "touchCanceled(DisplayView*)", 2)) {
                touch_.bind(d_, view, CARWITH_SETTINGS_TOUCH_ATOM);
            }
            publish();
        }
        poll_.start(250, this);
    }

    ~SettingsTouchController() override {
        poll_.stop();
        touch_.cancel();
        if (d_) { XCloseDisplay(d_); d_ = nullptr; }
    }
};

} // namespace
} // namespace carwith

extern "C" __attribute__((visibility("default")))
DisplayView *LoadPlugin(void *, DisplayView *parent) {
    if (!parent) return nullptr;
    if (!carwith::verify_qtcar_build_ids()) {
        std::fputs("CarWithSettings: FAIL-CLOSED aborting LoadPlugin due to Build ID check failure\n", stderr);
        return nullptr;
    }
    const QString viewName = QString::fromAscii(CARWITH_SETTINGS_VIEW_NAME, -1);
    ExternalInteractiveView *view = new ExternalInteractiveView(parent, viewName, true);
    if (!view) return nullptr;

    view->setCompositeMode(static_cast<ExternalDisplayView::CompositeMode>(1));
    view->forceListenXDamageEvent(true);
    view->setAlwaysUpdateTexture(false);
    view->setTextureCoordinates(ViewBuffer::TopLeft);
    static_cast<AppWindow *>(parent)->showControls(false);
    view->autoResizeToParent(QRectF(0.0, 0.0, 100.0, 100.0));

    new carwith::SettingsTouchController(static_cast<AppWindow *>(parent), view);
    std::fprintf(stderr, "CarWithSettings: LoadPlugin ready (view=%s)\n", CARWITH_SETTINGS_VIEW_NAME);
    return view;
}
