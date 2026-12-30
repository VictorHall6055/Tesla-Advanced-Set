#ifndef CARWITH_QTCAR_WINDOW_H
#define CARWITH_QTCAR_WINDOW_H

#include <QtCore/QRect>
#include <QtCore/QRectF>
#include <QtCore/QSize>
#include <QtCore/QString>

enum TouchGesture : int { PairTouches = 1 };

class DisplayView {
public:
    DisplayView(DisplayView *, const char *);
    ~DisplayView();
    enum TouchBehavior : int { SingleTouch = 2 };
    void show(bool);
    void playAnimationSequence(const QString &, bool);
    void setViewName(const QString &);
    void setTouchBehavior(TouchBehavior, bool);
    void setTouchGesture(TouchGesture, bool);
    void autoResizeToParent(const QRectF &);
    void changeParent(DisplayView *);
    DisplayView *parentView() const;
    DisplayView *getSubViewByUIMarkupName(const QString &, bool);
    DisplayView *getNextSibling();
    DisplayView *getPreviousSibling();
    bool isVisible(DisplayView *);
    bool isInFrontOf(const DisplayView *) const;
    void raise(DisplayView *);
    void lower(DisplayView *);
    void setFrame(QRect);
    QSize size() const;
    void setCanClearKeyFocus(bool, bool);
    void layout();
    void placeRecursively();
    QRect relativePositionRect(DisplayView *) const;
};

class AppWindow : public DisplayView {
public:
    QRect contentRect() const;
    void showControls(bool);
    bool appIsAllowed() const;
};

namespace carwith {
bool placeBelowBlindSpot(DisplayView *center, DisplayView *content);
void installLayoutController(AppWindow *window, DisplayView *content);
bool reinstallLayoutController(AppWindow *window);
}

#endif /* CARWITH_QTCAR_WINDOW_H */
