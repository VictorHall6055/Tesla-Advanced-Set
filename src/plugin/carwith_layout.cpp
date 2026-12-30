/*
 * QtCar LayoutController for CarWith Stage 3 shell on Atom 2026.2.11.
 * Owns split/fullscreen placement, reverse-gear yield + D-gear restore,
 * park assist / blindspot / driver-alert yielding, VoiceCard stacking,
 * and day/night sync via X11 root properties (_CARWITH_*_V1).
 */
#include "../common/carwith_build.h"
#include "../common/carwith_protocol.h"
#include "../stage4/carwith_ipc.h"
#include "carwith_steering.h"
#include "carwith_values.h"
#include "layout_policy.h"
#include "qtcar_window.h"

#include <QtCore/QBasicTimer>
#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QList>
#include <QtCore/QPointer>
#include <QtCore/QSharedPointer>
#include <QtCore/QSocketNotifier>
#include <QtCore/QVariant>
#include "carwith_touch.h"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include "carwith_tweaks.h"
#include <cstdio>

class AppLauncherInfo;
class CenterDisplay : public DisplayView {
public:
    enum DismissBehavior : int { Standard = 7 };
    void addLauncherToBars(QSharedPointer<AppLauncherInfo>);
    void maximizeAppWindow(const QString &, bool);
};

class AppView;
class AppViewManagerCoriander {
public:
    AppWindow *getAppWindow(const QString &);
    AppView *appByName(const QString &);
    AppView *activeApp();
    bool currentAppExpanded();
    void dismissApp(const QString &);
    void selectApp(const QString &);
};

class AppLauncherInfo {
public:
    static QSharedPointer<AppLauncherInfo> makeApp(AppView *, CenterDisplay::DismissBehavior);
};

class AppLauncher {
public:
    bool isOpen() const;
    QSharedPointer<const AppLauncherInfo> getLauncherInfo(const QString &);
    void setLauncherAvailable(const QString &);
    void setLauncherUnavailable(const QString &);
    void updateVisibleIcons();
};

class PopupView {
public:
    bool isPopupActive();
};

class ViewBuffer {
public:
    enum ResizeMode : int { Default = 0, Stretch = 1 };
};

class ExternalDisplayView : public DisplayView {
public:
    enum CompositeMode : int {};
    void setCompositeMode(CompositeMode);
    void setResizeMode(ViewBuffer::ResizeMode);
    void setAlwaysUpdateTexture(bool);
    void forceListenXDamageEvent(bool);
};

class PRNDSidePanel : public DisplayView {
public:
    static PRNDSidePanel *getPRNDSlidePanel();
};

class ShiftStateDataValueDataHolder;
template<class T> class TypedDataValue {
public:
    QVariant variant() const;
};

namespace VehicleUtils {
bool isGearValid();
bool isGearReverse();
}

extern CenterDisplay *theCenterDisplay;
extern AppViewManagerCoriander *theAppViewManager;
extern DisplayView *theStatusBar;
extern TypedDataValue<ShiftStateDataValueDataHolder> VAPI_shiftState;

namespace carwith {
namespace {

int readGearSafe() {
    if (!VehicleUtils::isGearValid()) return CW_GEAR_UNKNOWN;
    if (VehicleUtils::isGearReverse()) return CW_GEAR_R;
    bool ok = false;
    const int val = VAPI_shiftState.variant().toInt(&ok);
    if (!ok) return CW_GEAR_UNKNOWN;
    if (val >= CW_GEAR_P && val <= CW_GEAR_D) return val;
    return CW_GEAR_UNKNOWN;
}

class CarWithLayoutController final : public QObject {
    const QString name_ = QString::fromAscii(CARWITH_APP_NAME);
    QPointer<QObject> window_, center_, launcher_;
    QPointer<QObject> contentObject_;
    DisplayView *contentView_ = nullptr;
    QPointer<QObject> camera_;
    QList<QPointer<QObject>> blockers_;
    bool watchingCamera_ = false;
    bool cameraVisible_ = false;
    qint64 cameraLastActive_ = 0;

    bool presented_ = false;
    bool fullScreenEngaged_ = false;
    bool bottomBarSlid_ = false;
    bool recheckLayers_ = false;
    bool dragFollowing_ = false;
    bool dragPending_ = false;
    bool animActive_ = false;
    bool animToFull_ = false;
    qint64 animStartMs_ = 0;
    QRect dragStartSplit_ = QRect(740, 80, 1180, 1020);
    QRect dragEndFull_ = QRect(0, 0, 1920, 1200);
    QRect animFromRect_;
    QRect animToRect_;
    QBasicTimer animTimer_;
    QPointer<QObject> cluster_, cards_, cardLayer_, cardBelow_, cardAbove_;
    QPointer<QObject> origParent_, origPrevSibling_, origNextSibling_;
    QRect origLocalFrame_;
    QRect cardFrame_;
    QSize restoreSize_;

    LayoutPolicy policy_;
    QtCarTouch touch_;
    QElapsedTimer clock_;
    QBasicTimer refresh_;
    QSocketNotifier *requestNotifier_ = nullptr;
    qint64 nextLauncherCheck_ = 5000;
    bool requestPending_ = false;
    bool prefsPending_ = false;
    bool applying_ = false;
    bool refreshAfterApply_ = false;
    bool hadForeground_ = false;
    bool uninstalled_ = false;

    Display *d_ = nullptr;
    Atom atomLayout_ = None;
    Atom atomRequest_ = None;
    Atom atomLastLayout_ = None;
    Atom atomRestore_ = None;
    Atom atomDiag_ = None;
    Atom atomLinkStat_ = None;
    Atom atomWheel_ = None;
    Atom atomDrag_ = None;
    uint32_t wheelSeq_ = 0;
    QPointer<QObject> steering_;
    CarWithTweaks *tweaks_ = nullptr;

    QSize pubSize_;
    uint32_t pubFlags_ = 0xffffffffu;
    int pubGear_ = -1;
    uint32_t pubYields_ = 0xffffffffu;
    uint32_t pubRestores_ = 0xffffffffu;
    int pubCountdown_ = -1;

    AppWindow *appWindow() const { return reinterpret_cast<AppWindow *>(window_.data()); }
    DisplayView *content() const { return contentObject_ ? contentView_ : nullptr; }

    QSize contentSize() const {
        if (presented_ && content()) {
            const QSize s = content()->size();
            if (s.width() > 0 && s.height() > 0) return s;
        }
        return appWindow() ? appWindow()->contentRect().size() : QSize(1180, 1020);
    }

    bool readCardinals(Atom prop, unsigned long *out, unsigned long want) const {
        if (!d_ || prop == None) return false;
        Atom type = None;
        int fmt = 0;
        unsigned long n = 0, extra = 0;
        unsigned char *data = nullptr;
        bool ok = false;
        if (XGetWindowProperty(d_, DefaultRootWindow(d_), prop, 0, long(want), False, XA_CARDINAL,
                               &type, &fmt, &n, &extra, &data) == Success &&
            data && type == XA_CARDINAL && fmt == 32 && n >= want) {
            const auto *vals = reinterpret_cast<const unsigned long *>(data);
            for (unsigned long i = 0; i < want; ++i) out[i] = vals[i];
            ok = true;
        }
        if (data) XFree(data);
        return ok;
    }

    void readPreferences() {
        prefsPending_ = false;
        unsigned long vals[3] = {1, 0, 1};
        if (readCardinals(atomRestore_, vals, 3)) {
            policy_.configurePreferences(vals[0] != 0, int(vals[1]), vals[2] != 0);
        }
    }

    void saveLayout() {
        if (!d_ || atomLastLayout_ == None) return;
        const unsigned long v = static_cast<unsigned long>(policy_.desiredLayout());
        XChangeProperty(d_, DefaultRootWindow(d_), atomLastLayout_, XA_CARDINAL, 32,
                        PropModeReplace, reinterpret_cast<const unsigned char *>(&v), 1);
        XFlush(d_);
    }

    QObject *findLauncher() const {
        QObject *found = nullptr;
        if (!center_) return nullptr;
        const QList<QObject *> ch = center_->children();
        for (int i = 0; i < ch.size(); ++i) {
            QObject *c = ch.at(i);
            if (!c->inherits("AppLauncher")) continue;
            if (found) return nullptr;
            found = c;
        }
        return found;
    }

    void checkLauncher() {
        const qint64 now = clock_.elapsed();
        if (now < nextLauncherCheck_) return;
        nextLauncherCheck_ = now + 5000;
        if (center_.data() != reinterpret_cast<QObject *>(theCenterDisplay)) return;
        launcher_ = findLauncher();
        if (!launcher_) return;
        auto *bar = reinterpret_cast<AppLauncher *>(launcher_.data());
        if (!bar->getLauncherInfo(name_).isNull() || readQtCarInt("GUI_allReady", 0) != 1 ||
            readQtCarBool("GUI_barAppsCustomizing", false)) {
            return;
        }
        AppView *view = theAppViewManager->appByName(name_);
        if (!view || theAppViewManager->getAppWindow(name_) != appWindow()) return;

        QPointer<QObject> guard(this);
        auto info = AppLauncherInfo::makeApp(view, CenterDisplay::Standard);
        if (info.isNull() || !guard || !window_ || !center_ || !launcher_ ||
            center_.data() != reinterpret_cast<QObject *>(theCenterDisplay) ||
            theAppViewManager->appByName(name_) != view) {
            return;
        }
        *reinterpret_cast<QString *>(reinterpret_cast<char *>(info.data()) +
                                     CARWITH_APPLAUNCHER_INFO_ICON_OFFSET) =
            QString::fromLatin1(CARWITH_ICON_PATH);
        if (!bar->getLauncherInfo(name_).isNull()) return;
        theCenterDisplay->addLauncherToBars(info);
        if (!guard || bar->getLauncherInfo(name_).isNull()) {
            nextLauncherCheck_ = now + 30000;
            return;
        }
        if (bar->getLauncherInfo(name_).data() != info.data()) return;
        bar->setLauncherAvailable(name_);
        bar->updateVisibleIcons();
        std::fputs("CarWith: restored launcher entry\n", stderr);
    }

    bool observe(QObject *obj, const char *signal, int slot,
                 Qt::ConnectionType conn = Qt::DirectConnection) {
        if (!obj) return false;
        const int idx = obj->metaObject()->indexOfSignal(signal);
        return idx >= 0 && QMetaObject::connect(obj, idx, this,
            QObject::staticMetaObject.methodCount() + slot, conn, nullptr);
    }

    bool bind() {
        if (!theCenterDisplay || !theAppViewManager) return false;
        QObject *view = reinterpret_cast<QObject *>(theAppViewManager->appByName(name_));
        if (!view || theAppViewManager->getAppWindow(name_) != appWindow()) return false;
        center_ = reinterpret_cast<QObject *>(theCenterDisplay);
        launcher_ = findLauncher();
        if (!observe(center_, "popupWillShow(PopupView*)", 0) || !(d_ = XOpenDisplay(nullptr))) {
            std::fputs("CarWith: layout bind failed\n", stderr);
            deleteLater();
            return false;
        }
        atomLayout_ = XInternAtom(d_, CARWITH_LAYOUT_ATOM, False);
        atomRequest_ = XInternAtom(d_, CARWITH_REQUEST_ATOM, False);
        atomLastLayout_ = XInternAtom(d_, CARWITH_LAST_LAYOUT_ATOM, False);
        atomRestore_ = XInternAtom(d_, CARWITH_RESTORE_ATOM, False);
        atomDiag_ = XInternAtom(d_, CARWITH_DIAG_ATOM, False);
        atomLinkStat_ = XInternAtom(d_, CARWITH_LINK_STAT_ATOM, False);
        atomWheel_ = XInternAtom(d_, CARWITH_WHEEL_ATOM, False);
        atomDrag_ = XInternAtom(d_, CARWITH_DRAG_ATOM, False);
        steering_ = installSteeringBridge(this, &CarWithLayoutController::onWheelKey, this);
        if (!tweaks_) tweaks_ = new CarWithTweaks(d_);
        XSelectInput(d_, DefaultRootWindow(d_), PropertyChangeMask);
        readPreferences();

        unsigned long saved = CW_LAYOUT_SPLIT;
        if (readCardinals(atomLastLayout_, &saved, 1) &&
            (saved == CW_LAYOUT_SPLIT || saved == CW_LAYOUT_FULL)) {
            policy_.seedSavedLayout(static_cast<CarWithLayoutMode>(saved));
        }
        XDeleteProperty(d_, DefaultRootWindow(d_), atomRequest_);

        requestNotifier_ = new QSocketNotifier(ConnectionNumber(d_), QSocketNotifier::Read, this);
        if (!observe(requestNotifier_, "activated(int)", 6)) {
            delete requestNotifier_;
            requestNotifier_ = nullptr;
        }
        observe(view, "appStateChanged(State)", 2);
        observe(center_, "disclosureAreaChanged(QRect)", 7);

        static const char *const dvNames[] = {
            "GUI_blindspotCameraShowing",
            "GUI_parkAssistActive",
            "GUI_backupCameraShowing",
            "GUI_centerDisplayTakeOverNow",
            "DAS_autopilotHandsOnState",
            "APP_DDAWSystemStatus",
            "GUI_carAssistMicActive",
            "GUI_dayMode",
            "GUI_hvacPopupActive",
            "GUI_controlsDrawerVizVisible",
            "CD_displayState",
            "VAPI_shiftState",
            "GUI_driverDrowsinessWarningEnabled"
        };
        for (size_t i = 0; i < sizeof(dvNames) / sizeof(dvNames[0]); ++i) {
            if (QObject *dv = findQtCarValue(dvNames[i])) {
                observe(dv, "valueChanged(DataValue*)", 2, Qt::AutoConnection);
            }
        }

        if (contentObject_ &&
            observe(contentObject_, "touched(DisplayView*,QPoint)", 3) &&
            observe(contentObject_, "dragged(DisplayView*,QSize)", 4) &&
            (observe(contentObject_, "released(DisplayView*,QPoint)", 4) ||
             observe(contentObject_, "released(DisplayView*)", 4)) &&
            observe(contentObject_, "touchCanceled(DisplayView*)", 5)) {
            touch_.bind(d_, content(), CARWITH_TOUCH_ATOM,
                        reinterpret_cast<DisplayView *>(theCenterDisplay));
        }
        if (content()) {
            auto *ext = static_cast<ExternalDisplayView *>(content());
            ext->setResizeMode(ViewBuffer::Stretch);
        }
        std::fprintf(stderr, "CarWith: layout controller bound (touch=%d, resizeMode=Stretch)\n", touch_.enabled() ? 1 : 0);
        if (DisplayView *bar = findBottomBar()) bar->show(true);
        bottomBarSlid_ = false;
        return true;
    }

    static bool isVoiceCard(QObject *child) {
        return child && (child->inherits("VoiceRecCard") ||
                         child->inherits("WakeWordCard") ||
                         child->inherits("CarAssist::CarAssistCard"));
    }

    static DisplayView *nativeView(const QPointer<QObject> &p) {
        return reinterpret_cast<DisplayView *>(p.data());
    }

    void restoreCards() {
        DisplayView *layer = nativeView(cardLayer_);
        DisplayView *parent = nativeView(cluster_);
        DisplayView *stack = nativeView(cards_);
        cardLayer_ = nullptr;
        if (!layer || !parent || !stack || parent->parentView() != layer ||
            stack->parentView() != layer) {
            return;
        }
        stack->changeParent(parent);
        stack->setFrame(cardFrame_);
        DisplayView *above = nativeView(cardAbove_);
        DisplayView *below = nativeView(cardBelow_);
        if (above && above->parentView() == parent) stack->lower(above);
        else if (below && below->parentView() == parent) stack->raise(below);
    }

    void watchCards() {
        if (cards_ || !cluster_) return;
        cardLayer_ = nullptr;
        const QList<QObject *> ch = cluster_->children();
        for (int i = 0; i < ch.size(); ++i) {
            QObject *child = ch.at(i);
            if (!child->inherits("PrimaryCardContainer")) continue;
            if (reinterpret_cast<DisplayView *>(child)->parentView() != nativeView(cluster_)) continue;
            cards_ = child;
            observe(child, "cardsChanged()", 8);
            observe(child, "cardDidShow(CardView*)", 8);
            observe(child, "cardDidHide(CardView*)", 8);
            const QList<QObject *> cardChildren = child->children();
            for (int j = 0; j < cardChildren.size(); ++j) {
                if (isVoiceCard(cardChildren.at(j))) {
                    observe(cardChildren.at(j), "visibleFlagChanged(DisplayView*)", 8);
                }
            }
            break;
        }
    }

    bool voiceCardShowing() const {
        if (readQtCarBool("GUI_carAssistMicActive", false)) return true;
        if (!cards_) return false;
        DisplayView *stack = nativeView(cards_);
        const QList<QObject *> ch = cards_->children();
        for (int i = 0; i < ch.size(); ++i) {
            QObject *child = ch.at(i);
            if (!isVoiceCard(child)) continue;
            DisplayView *card = reinterpret_cast<DisplayView *>(child);
            if (card->parentView() == stack && card->isVisible(card)) return true;
        }
        return false;
    }

    void syncVoiceCards() {
        if (!presented_ || !content() || !cluster_) return;
        watchCards();
        if (!cards_) return;
        DisplayView *stack = nativeView(cards_);
        DisplayView *parent = nativeView(cluster_);
        DisplayView *layer = content()->parentView();
        if (cardLayer_ && stack->parentView() != nativeView(cardLayer_)) cardLayer_ = nullptr;
        if (!layer || parent->parentView() != layer || !parent->isVisible(layer) ||
            !voiceCardShowing()) {
            if (cardLayer_) restoreCards();
            return;
        }
        if (!cardLayer_) {
            if (stack->parentView() != parent) return;
            const QRect frame = stack->relativePositionRect(layer);
            cardFrame_ = stack->relativePositionRect(parent);
            if (!frame.isValid() || !cardFrame_.isValid()) return;
            touch_.cancel();
            cardBelow_ = reinterpret_cast<QObject *>(stack->getPreviousSibling());
            cardAbove_ = reinterpret_cast<QObject *>(stack->getNextSibling());
            cardLayer_ = reinterpret_cast<QObject *>(layer);
            stack->changeParent(layer);
            stack->setFrame(frame);
        }
        if (stack->parentView() == layer && content()->getNextSibling() != stack) {
            stack->raise(content());
        }
    }

    QObject *findClusterWindow() const {
        if (!theCenterDisplay) return nullptr;
        DisplayView *popups = theCenterDisplay->getSubViewByUIMarkupName(QString::fromLatin1("popups"), false);
        if (!popups) return nullptr;
        const QList<QObject *> children = reinterpret_cast<QObject *>(popups)->children();
        for (int i = 0; i < children.size(); ++i) {
            if (children.at(i)->inherits("ClusterWindow")) return children.at(i);
        }
        return reinterpret_cast<QObject *>(
            popups->getSubViewByUIMarkupName(QString::fromLatin1("ClusterWindow"), false));
    }

    static DisplayView *findBarInTree(QObject *root) {
        if (!root) return nullptr;
        const QList<QObject *> ch = root->children();
        for (int i = 0; i < ch.size(); ++i) {
            QObject *c = ch.at(i);
            if (c->inherits("BottomBarView") || c->inherits("CustomizableBarView")) {
                return reinterpret_cast<DisplayView *>(c);
            }
            if (DisplayView *nested = findBarInTree(c)) return nested;
        }
        return nullptr;
    }

    DisplayView *findBottomBar() const {
        if (!theCenterDisplay) return nullptr;
        if (DisplayView *byName = theCenterDisplay->getSubViewByUIMarkupName(
                QString::fromLatin1("BottomBar"), false)) {
            return byName;
        }
        return findBarInTree(reinterpret_cast<QObject *>(theCenterDisplay));
    }

    int fullscreenTargetHeight(int gear) const {
        (void)gear;
        /* Always leave Tesla's native BottomBar (y=1100..1200) untouched & visible
         * so AC, volume, and launcher bar never go black. */
        if (theCenterDisplay) {
            DisplayView *center = reinterpret_cast<DisplayView *>(theCenterDisplay);
            if (DisplayView *bar = findBottomBar()) {
                const QRect rect = bar->relativePositionRect(center);
                if (rect.y() >= 900 && rect.y() < 1190) return rect.y();
            }
        }
        return 1100;
    }

    void setFullScreenChrome(bool enable, int gear = CW_GEAR_UNKNOWN) {
        (void)gear;
        /* Only hide top StatusBar; NEVER call BottomBar->show(false) because hiding
         * Tesla's native BottomBar breaks its compositor backing and turns it black on restore.
         * Keeping BottomBar visible (1920x1096 fullscreen) also keeps AC/volume/launcher live. */
        if (enable) {
            if (theStatusBar) theStatusBar->show(false);
            if (DisplayView *bar = findBottomBar()) bar->show(true);
            fullScreenEngaged_ = true;
        } else {
            if (fullScreenEngaged_ && theStatusBar) theStatusBar->show(true);
            if (DisplayView *bar = findBottomBar()) bar->show(true);
            bottomBarSlid_ = false;
            fullScreenEngaged_ = false;
        }
    }

    bool checkOverlayOrder() {
        if (placeBelowBlindSpot(theCenterDisplay, content())) {
            QObject *current = findClusterWindow();
            if (cluster_ != current) {
                restoreCards();
                cards_ = nullptr;
                cluster_ = current;
            }
            return true;
        }
        restoreContent();
        policy_.markPresentFailed();
        return false;
    }

    static QRect lerpRect(const QRect &a, const QRect &b, double t) {
        if (t <= 0.0) return a;
        if (t >= 1.0) return b;
        const int x = int(a.x() + (b.x() - a.x()) * t + 0.5);
        const int y = int(a.y() + (b.y() - a.y()) * t + 0.5);
        const int w = int(a.width() + (b.width() - a.width()) * t + 0.5);
        const int h = int(a.height() + (b.height() - a.height()) * t + 0.5);
        return QRect(x, y, w, h);
    }

    void stopAnimation() {
        if (animTimer_.isActive()) animTimer_.stop();
        animActive_ = false;
    }

    void ensureSplitGeometryCached() {
        if (appWindow()) {
            const QSize aw = appWindow()->contentRect().size();
            if (aw.isValid() && aw.width() >= 600 && aw.width() <= 1220) {
                restoreSize_ = aw;
            }
        }
        if (!theCenterDisplay || !content()) return;
        DisplayView *view = content();
        DisplayView *center = reinterpret_cast<DisplayView *>(theCenterDisplay);
        if (!presented_ && !dragFollowing_ && !animActive_) {
            if (view->parentView() && view->parentView() != center) {
                origParent_ = reinterpret_cast<QObject *>(view->parentView());
                origPrevSibling_ = reinterpret_cast<QObject *>(view->getPreviousSibling());
                origNextSibling_ = reinterpret_cast<QObject *>(view->getNextSibling());
                origLocalFrame_ = view->relativePositionRect(view->parentView());
                std::fprintf(stderr, "CarWith: cached origParent=%p (isWin=%d) local=(%d,%d %dx%d)\n",
                             (void *)origParent_.data(),
                             (origParent_.data() == window_.data()) ? 1 : 0,
                             origLocalFrame_.x(), origLocalFrame_.y(),
                             origLocalFrame_.width(), origLocalFrame_.height());
            }
            const QRect r = view->relativePositionRect(center);
            if (r.isValid() && r.width() >= 600 && r.width() <= 1220) {
                dragStartSplit_ = r;
                if (!restoreSize_.isValid()) restoreSize_ = r.size();
            }
        }
        if (!restoreSize_.isValid() || restoreSize_.width() > 1220) {
            restoreSize_ = QSize(1180, 1020);
        }
    }

    void beginSmoothAnimation(bool toFull, const QRect &fromRect, const QRect &toRect) {
        DisplayView *view = content();
        if (!view || !theCenterDisplay) return;
        static_cast<ExternalDisplayView *>(view)->setResizeMode(ViewBuffer::Stretch);
        DisplayView *center = reinterpret_cast<DisplayView *>(theCenterDisplay);
        if (view->parentView() != center) {
            view->changeParent(center);
        }
        view->setFrame(fromRect);
        (void)placeBelowBlindSpot(theCenterDisplay, view);
        view->show(true);

        animFromRect_ = fromRect;
        animToRect_ = toRect;
        animToFull_ = toFull;
        animStartMs_ = clock_.elapsed();
        animActive_ = true;
        if (!animTimer_.isActive()) animTimer_.start(16, this);
    }

    void stepAnimation() {
        if (!animActive_) {
            if (animTimer_.isActive()) animTimer_.stop();
            return;
        }
        DisplayView *view = content();
        if (!view || !theCenterDisplay) {
            stopAnimation();
            return;
        }
        const qint64 elapsed = clock_.elapsed() - animStartMs_;
        const double duration = 180.0;
        double u = double(elapsed) / duration;
        if (u > 1.0) u = 1.0;
        if (u >= 1.0) {
            stopAnimation();
            if (animToFull_) {
                const int gear = readGearSafe();
                setFullScreenChrome(true, gear);
                presented_ = true;
                if (checkOverlayOrder()) {
                    view->show(true);
                }
            } else {
                restoreContentImmediate();
            }
            publish(readState());
            return;
        }
        const double inv = 1.0 - u;
        const double ease = 1.0 - inv * inv * inv; /* cubic ease-out */
        const QRect cur = lerpRect(animFromRect_, animToRect_, ease);
        DisplayView *center = reinterpret_cast<DisplayView *>(theCenterDisplay);
        if (view->parentView() == center) {
            view->setFrame(cur);
        } else if (view->parentView()) {
            const QRect pr = view->parentView()->relativePositionRect(center);
            view->setFrame(cur.translated(-pr.topLeft()));
        }
    }

    void handleDragProperty() {
        dragPending_ = false;
        if (!d_ || atomDrag_ == None || !content() || !theCenterDisplay) return;
        unsigned long dv[2] = {0, 0};
        if (!readCardinals(atomDrag_, dv, 2)) return;
        const bool active = (dv[0] != 0ul);
        int permille = int(dv[1]);
        if (permille < 0) permille = 0;
        if (permille > 1000) permille = 1000;

        WindowState s = readState();
        if (!s.active || !s.allowed || s.reverseGearOrCam || s.covered) {
            if (dragFollowing_) {
                dragFollowing_ = false;
                restoreContentImmediate();
            }
            return;
        }

        DisplayView *view = content();
        DisplayView *center = reinterpret_cast<DisplayView *>(theCenterDisplay);
        if (active) {
            stopAnimation();
            touch_.setAllowLiveResize(true);
            if (!dragFollowing_) {
                ensureSplitGeometryCached();
                const int gear = readGearSafe();
                dragEndFull_ = QRect(0, 0, 1920, fullscreenTargetHeight(gear));
                dragFollowing_ = true;
                static_cast<ExternalDisplayView *>(view)->setResizeMode(ViewBuffer::Stretch);
                if (view->parentView() != center) {
                    view->changeParent(center);
                }
            }
            const double t = double(permille) / 1000.0;
            const QRect cur = lerpRect(dragStartSplit_, dragEndFull_, t);
            view->setFrame(cur);
            (void)placeBelowBlindSpot(theCenterDisplay, view);
            view->show(true);
            if (theStatusBar) theStatusBar->show(permille <= 350);
        } else if (dragFollowing_) {
            touch_.setAllowLiveResize(false);
            dragFollowing_ = false;
            const QRect cur = view->relativePositionRect(center);
            const bool snapFull = (permille >= 500) || (policy_.desiredLayout() == CW_LAYOUT_FULL && permille > 0);
            beginSmoothAnimation(snapFull, cur, snapFull ? dragEndFull_ : dragStartSplit_);
        }
    }

    void presentContent() {
        DisplayView *view = content();
        if (!view || !theCenterDisplay) return;
        if (animActive_ && animToFull_) {
            presented_ = true;
            setFullScreenChrome(true, readGearSafe());
            return;
        }
        if (presented_ && !dragFollowing_ && !animActive_) return;
        touch_.setAllowLiveResize(false);
        touch_.cancel();
        ensureSplitGeometryCached();

        const int gear = readGearSafe();
        setFullScreenChrome(true, gear);
        const int targetH = fullscreenTargetHeight(gear);
        dragEndFull_ = QRect(0, 0, 1920, targetH);

        DisplayView *center = reinterpret_cast<DisplayView *>(theCenterDisplay);
        const QRect startRect = view->relativePositionRect(center);
        dragFollowing_ = false;
        presented_ = true;
        beginSmoothAnimation(true,
                             startRect.isValid() ? startRect : dragStartSplit_,
                             dragEndFull_);
        std::fprintf(stderr, "CarWith: smooth fullscreen anim -> 1920x%d gear=%d\n", targetH, gear);
    }

    void restoreContentImmediate() {
        stopAnimation();
        touch_.setAllowLiveResize(false);
        dragFollowing_ = false;
        restoreCards();
        DisplayView *view = content();
        setFullScreenChrome(false);
        if (!view) { presented_ = false; return; }
        touch_.cancel();
        const QSize sz = (restoreSize_.isValid() && restoreSize_.width() <= 1220)
            ? restoreSize_
            : (appWindow() ? appWindow()->contentRect().size() : QSize(1180, 1020));
        if (window_) {
            DisplayView *winView = reinterpret_cast<DisplayView *>(window_.data());
            view->changeParent(winView);
            view->setFrame(QRect(QPoint(0, 0), sz));
            view->autoResizeToParent(QRectF(0.0, 0.0, 100.0, 100.0));
            auto *ext = static_cast<ExternalDisplayView *>(view);
            ext->setCompositeMode(static_cast<ExternalDisplayView::CompositeMode>(1));
            ext->setResizeMode(ViewBuffer::Stretch);
            ext->setAlwaysUpdateTexture(false);
            ext->forceListenXDamageEvent(true);
            view->show(true);
            DisplayView *center = reinterpret_cast<DisplayView *>(theCenterDisplay);
            std::fprintf(stderr, "CarWith: split content restored %dx%d winVis=%d viewVis=%d\n",
                         sz.width(), sz.height(),
                         center ? (winView->isVisible(center) ? 1 : 0) : -1,
                         center ? (view->isVisible(center) ? 1 : 0) : -1);
        }
        presented_ = false;
    }

    void restoreContent(bool animate = true) {
        DisplayView *view = content();
        if (!view || !theCenterDisplay) {
            restoreContentImmediate();
            return;
        }
        if (animActive_ && !animToFull_ && animate) {
            return; /* shrink glide already running from handleDragProperty */
        }
        if (!animate || (!presented_ && !dragFollowing_)) {
            restoreContentImmediate();
            return;
        }
        touch_.cancel();
        dragFollowing_ = false;
        DisplayView *center = reinterpret_cast<DisplayView *>(theCenterDisplay);
        const QRect cur = view->relativePositionRect(center);
        setFullScreenChrome(false);
        beginSmoothAnimation(false, cur.isValid() ? cur : dragEndFull_, dragStartSplit_);
    }

    WindowState readState() const {
        WindowState s;
        AppView *active = theAppViewManager ? theAppViewManager->activeApp() : nullptr;
        AppView *mine = theAppViewManager ? theAppViewManager->appByName(name_) : nullptr;
        s.active = active && mine && active == mine;
        s.settled = s.active && theAppViewManager->currentAppExpanded();
        s.otherApp = active && mine && active != mine;
        s.gear = readGearSafe();
        const int cd = readQtCarInt("CD_displayState", 1);
        s.screenActive = (cd != 0);
        s.covered = !s.screenActive || !blockers_.isEmpty() ||
            (launcher_ && reinterpret_cast<AppLauncher *>(launcher_.data())->isOpen()) ||
            readQtCarBool("GUI_hvacPopupActive", false) ||
            readQtCarBool("GUI_controlsDrawerVizVisible", false);
        s.allowed = appWindow() ? appWindow()->appIsAllowed() : false;
        s.reverseGearOrCam = (s.gear == CW_GEAR_R) ||
                             readQtCarBool("GUI_backupCameraShowing", false) ||
                             watchingCamera_;
        s.parkAssist = readQtCarBool("GUI_parkAssistActive", false);
        s.blindSpot = readQtCarBool("GUI_blindspotCameraShowing", false);
        const int handsOn = readQtCarInt("DAS_autopilotHandsOnState", 0);
        const int ddaw = readQtCarInt("APP_DDAWSystemStatus", 0);
        const bool ddawEnabled = readQtCarBool("GUI_driverDrowsinessWarningEnabled", true);
        const bool handsAlert = (handsOn >= 3 && handsOn <= 10 && handsOn != 8);
        s.driverAlert = readQtCarBool("GUI_centerDisplayTakeOverNow", false) ||
                        handsAlert || (ddaw == 1 && ddawEnabled);
        s.voiceActive = voiceCardShowing();
        s.dayMode = readQtCarBool("GUI_dayMode", true);
        s.presented = presented_;
        s.wide = contentSize().width() > 1180;
        return s;
    }

    void publishLiveViewport(const QSize &sz, bool fullHint) {
        if (!d_ || sz.width() < 600 || sz.height() < 400) return;
        WindowState s = readState();
        uint32_t flags = policy_.buildFlags(s, touch_.enabled());
        if (fullHint || sz.width() > 1220) flags |= CW_FLAG_FULLSCREEN;
        else flags &= ~CW_FLAG_FULLSCREEN;
        if (sz != pubSize_ || flags != pubFlags_ || s.gear != pubGear_) {
            const uint32_t yields = policy_.reverseYieldCount();
            unsigned long vals[6] = {
                static_cast<unsigned long>(sz.width()),
                static_cast<unsigned long>(sz.height()),
                static_cast<unsigned long>(flags),
                static_cast<unsigned long>(s.gear),
                static_cast<unsigned long>(s.dayMode ? 1 : 0),
                static_cast<unsigned long>(yields)
            };
            XChangeProperty(d_, DefaultRootWindow(d_), atomLayout_, XA_CARDINAL, 32,
                            PropModeReplace, reinterpret_cast<const unsigned char *>(vals), 6);
            XFlush(d_);
            pubSize_ = sz;
            pubFlags_ = flags;
            pubGear_ = s.gear;
            pubYields_ = yields;
        }
    }

    void publish(const WindowState &s) {
        /* During live drag or smooth glide, publishLiveViewport() streams 60Hz logical sizes
         * directly while carwith-view4 keeps its X11 window fixed at 1920x1100 (zero XResizeWindow). */
        if (!d_ || animActive_ || dragFollowing_) return;
        const QSize sz = contentSize();
        if (presented_ && sz.width() <= 1180) return;
        const uint32_t flags = policy_.buildFlags(s, touch_.enabled());
        const uint32_t yields = policy_.reverseYieldCount();
        const uint32_t restores = policy_.reverseRestoreCount();
        const int countdown = policy_.countdownSec();
        const bool diagChanged = (yields != pubYields_ || restores != pubRestores_ || countdown != pubCountdown_);

        if (sz != pubSize_ || flags != pubFlags_ || s.gear != pubGear_ || yields != pubYields_) {
            if (sz.width() >= 600 && sz.height() >= 400) {
                unsigned long vals[6] = {
                    static_cast<unsigned long>(sz.width()),
                    static_cast<unsigned long>(sz.height()),
                    static_cast<unsigned long>(flags),
                    static_cast<unsigned long>(s.gear),
                    static_cast<unsigned long>(s.dayMode ? 1 : 0),
                    static_cast<unsigned long>(yields)
                };
                XChangeProperty(d_, DefaultRootWindow(d_), atomLayout_, XA_CARDINAL, 32,
                                PropModeReplace, reinterpret_cast<const unsigned char *>(vals), 6);
                pubSize_ = sz;
                pubFlags_ = flags;
                pubGear_ = s.gear;
                pubYields_ = yields;
            }
        }
        if (diagChanged) {
            unsigned long diag[4] = {1UL, yields, restores, static_cast<unsigned long>(countdown)};
            XChangeProperty(d_, DefaultRootWindow(d_), atomDiag_, XA_CARDINAL, 32,
                            PropModeReplace, reinterpret_cast<const unsigned char *>(diag), 4);
            pubRestores_ = restores;
            pubCountdown_ = countdown;
        }
        XFlush(d_);
    }

    void drainNotifications() {
        while (d_ && XPending(d_)) {
            XEvent ev;
            XNextEvent(d_, &ev);
            if (ev.type != PropertyNotify || ev.xproperty.window != DefaultRootWindow(d_)) continue;
            if (ev.xproperty.atom == atomRestore_) prefsPending_ = true;
            if (ev.xproperty.atom == atomDrag_ && ev.xproperty.state == PropertyNewValue) {
                dragPending_ = true;
            }
            if (ev.xproperty.atom == atomRequest_ && ev.xproperty.state == PropertyNewValue) {
                requestPending_ = true;
            }
        }
    }

    QList<unsigned> takeRequests() {
        QList<unsigned> out;
        drainNotifications();
        if (!requestPending_ || !d_) return out;
        requestPending_ = false;
        Atom type = None;
        int fmt = 0;
        unsigned long n = 0, extra = 0;
        unsigned char *data = nullptr;
        if (XGetWindowProperty(d_, DefaultRootWindow(d_), atomRequest_, 0, 8, True, XA_CARDINAL,
                               &type, &fmt, &n, &extra, &data) == Success && data) {
            if (type == XA_CARDINAL && fmt == 32 && !extra) {
                const auto *vals = reinterpret_cast<const unsigned long *>(data);
                for (unsigned long i = 0; i < n; ++i) out.append(unsigned(vals[i]));
            } else {
                XDeleteProperty(d_, DefaultRootWindow(d_), atomRequest_);
            }
        }
        if (data) XFree(data);
        return out;
    }

    void dismissCamera() {
        if (camera_) QObject::disconnect(camera_, nullptr, this, nullptr);
        camera_ = nullptr;
        watchingCamera_ = false;
        cameraVisible_ = false;
    }

    void refreshSoon() {
        if (applying_) { refreshAfterApply_ = true; return; }
        if (!refresh_.isActive()) refresh_.start(0, this);
    }

    void apply(unsigned requestCode) {
        if (requestCode == CW_REQ_UNINSTALL) {
            setSteeringBridgeActive(steering_.data(), false);
            if (tweaks_) tweaks_->restoreAll();
            restoreContentImmediate();
            if (theAppViewManager) {
                theAppViewManager->dismissApp(name_);
                theAppViewManager->dismissApp(QString::fromUtf8(CARWITH_SETTINGS_APP_NAME));
            }
            if (!launcher_) launcher_ = findLauncher();
            if (launcher_) {
                auto *bar = reinterpret_cast<AppLauncher *>(launcher_.data());
                bar->setLauncherUnavailable(name_);
                bar->setLauncherUnavailable(QString::fromUtf8(CARWITH_SETTINGS_APP_NAME));
                bar->updateVisibleIcons();
            }
            uninstalled_ = true;
            refresh_.stop();
            std::fputs("CarWith: hidden CarWith + CarWithSettings from launcher for uninstall\n", stderr);
            return;
        }
        if (uninstalled_) return;
        WindowState s = readState();
        if ((hadForeground_ && !s.active) || s.reverseGearOrCam || s.covered) {
            touch_.cancel();
        }
        hadForeground_ = s.active;

        if ((presented_ || dragFollowing_ || animActive_) &&
            (s.reverseGearOrCam || !s.active || !s.allowed || s.covered)) {
            restoreContent(false);
            if (appWindow() && appWindow()->contentRect().width() > 1180) {
                theCenterDisplay->maximizeAppWindow(name_, false);
            }
            s = readState();
        }
        if (presented_ && (!cluster_ || recheckLayers_ || s.blindSpot)) {
            recheckLayers_ = false;
            if (!checkOverlayOrder()) s = readState();
        }

        const CarWithLayoutMode prevLayout = policy_.desiredLayout();
        const LayoutAction action = policy_.step(s, requestCode, clock_.elapsed());
        if (prevLayout != policy_.desiredLayout()) saveLayout();

        if (action == LayoutAction::Present) {
            QPointer<QObject> guard(this);
            presentContent();
            if (!guard || !window_ || !center_ || !theAppViewManager || !theCenterDisplay) return;
            s = readState();
        } else if (action == LayoutAction::Shrink || action == LayoutAction::Dismiss) {
            if (presented_ || dragFollowing_ || animActive_) {
                restoreContent(action == LayoutAction::Shrink && !s.reverseGearOrCam && s.active);
                s = readState();
            }
        }
        if (presented_ && !animActive_ && !dragFollowing_) {
            DisplayView *center = reinterpret_cast<DisplayView *>(theCenterDisplay);
            if (theStatusBar && center && theStatusBar->isVisible(center)) {
                theStatusBar->show(false);
            }
            const int targetH = fullscreenTargetHeight(s.gear);
            DisplayView *v = content();
            if (v && center) {
                const QRect cur = v->relativePositionRect(center);
                if (cur.topLeft() != QPoint(0, 0) || cur.width() != 1920 || cur.height() != targetH) {
                    const QPoint off = (v->parentView() == center)
                        ? QPoint(0, 0)
                        : v->parentView()->relativePositionRect(center).topLeft();
                    v->setFrame(QRect(QPoint(0, 0) - off, QSize(1920, targetH)));
                    if (!checkOverlayOrder()) s = readState();
                }
            }
        }
        if (presented_) syncVoiceCards();
        {
            unsigned long lst[4] = {0};
            const bool linkReady = readCardinals(atomLinkStat_, lst, 4) &&
                                   (lst[0] >= CW_LINK_AUTH && lst[0] <= CW_LINK_STREAMING);
            const bool wantWheel = linkReady && s.active && !s.reverseGearOrCam && !s.otherApp && !uninstalled_;
            setSteeringBridgeActive(steering_.data(), wantWheel);
        }
        publish(s);

        switch (action) {
        case LayoutAction::Select:
            theAppViewManager->selectApp(name_);
            break;
        case LayoutAction::Dismiss:
            theAppViewManager->dismissApp(name_);
            break;
        case LayoutAction::Shrink:
            if (!animActive_ && appWindow() && appWindow()->contentRect().width() > 1180) {
                theCenterDisplay->maximizeAppWindow(name_, false);
            }
            break;
        case LayoutAction::Present:
        case LayoutAction::Idle:
            break;
        }
    }

    int qt_metacall(QMetaObject::Call call, int id, void **args) override {
        id = QObject::qt_metacall(call, id, args);
        if (id < 0 || call != QMetaObject::InvokeMetaMethod) return id;
        if (id == 0 && args && args[1] && window_ && theAppViewManager) {
            QObject *popup = reinterpret_cast<QObject *>(*static_cast<PopupView **>(args[1]));
            touch_.cancel();
            if (popup && (popup->inherits("CameraPopup") || popup->inherits("CameraPopupV2"))) {
                if (camera_ != popup) {
                    if (camera_) QObject::disconnect(camera_, nullptr, this, nullptr);
                    camera_ = popup;
                    if (!observe(popup, "popupDismissed(PopupView*)", 1)) {
                        observe(popup, "popupDismissed()", 1);
                    }
                }
                cameraVisible_ = false;
                cameraLastActive_ = clock_.elapsed();
                watchingCamera_ = true;
                refreshSoon();
            } else if (popup && !blockers_.contains(popup)) {
                blockers_.append(popup);
                refreshSoon();
            }
        } else if (id == 1 && sender() == camera_.data()) {
            dismissCamera();
            refreshSoon();
        } else if (id == 2) {
            refreshSoon();
        } else if (id == 3 || id == 4) {
            if (!watchingCamera_ && blockers_.isEmpty()) touch_.update(content(), id == 3);
        } else if (id == 5) {
            touch_.cancel();
        } else if (id == 6) {
            drainNotifications();
            if (dragPending_) handleDragProperty();
            if (requestPending_ || prefsPending_) refreshSoon();
        } else if (id == 7) {
            touch_.cancel();
            recheckLayers_ = true;
            refreshSoon();
        } else if (id == 8) {
            if (presented_) refreshSoon();
        }
        return id - 9;
    }

    void timerEvent(QTimerEvent *ev) override {
        if (ev && animTimer_.isActive() && ev->timerId() == animTimer_.timerId()) {
            stepAnimation();
            return;
        }
        refresh_.stop();
        if (applying_ || uninstalled_) return;
        if (!window_ || QCoreApplication::closingDown()) { deleteLater(); return; }
        if (!d_ && !bind()) return;
        if (tweaks_) tweaks_->tick();
        if (!center_ || !theAppViewManager || !theCenterDisplay) { deleteLater(); return; }
        if (dragPending_) handleDragProperty();

        for (int i = blockers_.size() - 1; i >= 0; --i) {
            PopupView *popup = reinterpret_cast<PopupView *>(blockers_.at(i).data());
            if (!popup || !popup->isPopupActive()) blockers_.removeAt(i);
        }
        if (watchingCamera_) {
            PopupView *popup = reinterpret_cast<PopupView *>(camera_.data());
            if (popup && popup->isPopupActive()) {
                cameraVisible_ = true;
                cameraLastActive_ = clock_.elapsed();
            } else if (!popup || clock_.elapsed() - cameraLastActive_ >= (cameraVisible_ ? 600 : 1000)) {
                dismissCamera();
            }
        }
        QList<unsigned> actions = takeRequests();
        if (prefsPending_) readPreferences();
        if (actions.isEmpty()) actions.append(CW_REQ_NONE);

        QPointer<QObject> guard(this);
        applying_ = true;
        for (int i = 0; i < actions.size(); ++i) {
            apply(actions.at(i));
            if (!guard) return;
            if (!window_ || !center_ || !theAppViewManager || !theCenterDisplay) {
                deleteLater();
                return;
            }
        }
        checkLauncher();
        if (uninstalled_) return;
        if (!guard) return;
        applying_ = false;
        if (d_ && XQLength(d_)) drainNotifications();
        if (refreshAfterApply_ || requestPending_ || prefsPending_) refreshSoon();
        refreshAfterApply_ = false;
    }

public:
    CarWithLayoutController(AppWindow *app, DisplayView *content)
        : QObject(reinterpret_cast<QObject *>(content)),
          window_(reinterpret_cast<QObject *>(app)),
          contentObject_(reinterpret_cast<QObject *>(content)),
          contentView_(content) {
        setObjectName(QString::fromLatin1("CarWithLayoutController"));
        clock_.start();
        startTimer(100);
    }

    static void onWheelKey(void *ctx, int keycode, int action, int rawState) {
        auto *self = static_cast<CarWithLayoutController *>(ctx);
        if (!self || !self->d_ || self->atomWheel_ == None) return;
        const unsigned long vals[4] = {
            static_cast<unsigned long>(++self->wheelSeq_),
            static_cast<unsigned long>(keycode),
            static_cast<unsigned long>(action),
            static_cast<unsigned long>(rawState)
        };
        XChangeProperty(self->d_, DefaultRootWindow(self->d_), self->atomWheel_, XA_CARDINAL, 32,
                        PropModeReplace, reinterpret_cast<const unsigned char *>(vals), 4);
        XFlush(self->d_);
    }

    ~CarWithLayoutController() override {
        setSteeringBridgeActive(steering_.data(), false);
        if (tweaks_) {
            if (QCoreApplication::closingDown()) tweaks_->detach();
            else tweaks_->restoreAll();
            delete tweaks_;
            tweaks_ = nullptr;
        }
        if (!QCoreApplication::closingDown()) {
            if (presented_) restoreContent();
            else {
                restoreCards();
                setFullScreenChrome(false);
            }
        }
        delete requestNotifier_;
        if (d_) {
            touch_.cancel();
            if (atomLayout_ != None) XDeleteProperty(d_, DefaultRootWindow(d_), atomLayout_);
            if (atomWheel_ != None) XDeleteProperty(d_, DefaultRootWindow(d_), atomWheel_);
            XCloseDisplay(d_);
        }
    }
};

} // namespace

void installLayoutController(AppWindow *window, DisplayView *content) {
    new CarWithLayoutController(window, content);
}

bool reinstallLayoutController(AppWindow *window) {
    if (!window) return false;
    QObject *winObj = reinterpret_cast<QObject *>(window);
    const QList<QObject *> children = winObj->children();
    for (int i = 0; i < children.size(); ++i) {
        QObject *viewObj = children.at(i);
        if (!viewObj || !viewObj->inherits("ExternalInteractiveView")) continue;
        const QList<QObject *> vchildren = viewObj->children();
        for (int j = 0; j < vchildren.size(); ++j) {
            QObject *ctrl = vchildren.at(j);
            if (!ctrl) continue;
            bool match = (ctrl->objectName() == QString::fromLatin1("CarWithLayoutController"));
            if (!match) {
                const QList<QObject *> ckids = ctrl->children();
                for (int k = 0; k < ckids.size(); ++k) {
                    if (ckids.at(k) && ckids.at(k)->inherits("QSocketNotifier")) {
                        match = true;
                        break;
                    }
                }
            }
            if (match) {
                delete ctrl;
                break;
            }
        }
        installLayoutController(window, reinterpret_cast<DisplayView *>(viewObj));
        return true;
    }
    return false;
}

} // namespace carwith
