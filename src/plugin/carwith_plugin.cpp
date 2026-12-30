/*
 * libCarWithView.so — Atom 2026.2.11 QtCar LoadPlugin entrypoint.
 * Strictly fail-closed on GNU Build IDs and ExternalInteractiveView ABI size (0x900).
 */
#include "../common/carwith_build.h"
#include "qtcar_window.h"

#include <QtCore/QString>
#include <cstdio>

class ViewBuffer {
public:
    enum TextureCoordinates : int { TopLeft = 0 };
    enum ResizeMode : int { Default = 0, Stretch = 1 };
};

class ExternalDisplayView : public DisplayView {
public:
    enum CompositeMode : int {};
    void setCompositeMode(CompositeMode);
    void setTextureCoordinates(ViewBuffer::TextureCoordinates);
    void setResizeMode(ViewBuffer::ResizeMode);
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

extern "C" __attribute__((visibility("default")))
DisplayView *LoadPlugin(void *, DisplayView *parent) {
    if (!parent) {
        std::fputs("CarWith: FAIL-CLOSED LoadPlugin called with null parent\n", stderr);
        return nullptr;
    }
    if (!carwith::verify_qtcar_build_ids()) {
        std::fputs("CarWith: FAIL-CLOSED aborting LoadPlugin due to Build ID check failure\n", stderr);
        return nullptr;
    }

    const QString viewName = QString::fromAscii(CARWITH_VIEW_NAME, -1);
    ExternalInteractiveView *view = new ExternalInteractiveView(parent, viewName, true);
    if (!view) {
        std::fputs("CarWith: failed to allocate ExternalInteractiveView\n", stderr);
        return nullptr;
    }

    view->setCompositeMode(static_cast<ExternalDisplayView::CompositeMode>(1));
    view->setResizeMode(ViewBuffer::Stretch);
    view->forceListenXDamageEvent(true);
    view->setAlwaysUpdateTexture(false);
    view->setTextureCoordinates(ViewBuffer::TopLeft);
    static_cast<AppWindow *>(parent)->showControls(false);
    view->autoResizeToParent(QRectF(0.0, 0.0, 100.0, 100.0));

    carwith::installLayoutController(static_cast<AppWindow *>(parent), view);
    std::fprintf(stderr, "CarWith: LoadPlugin ready (ABI=0x%x, layer=true, view=%s)\n",
                 CARWITH_VIEW_SIZE, CARWITH_VIEW_NAME);
    return view;
}
