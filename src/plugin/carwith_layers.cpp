#include "qtcar_window.h"
#include <QtCore/QList>
#include <QtCore/QObject>

namespace carwith {

bool placeBelowBlindSpot(DisplayView *center, DisplayView *content) {
    if (!center || !content) return false;
    DisplayView *popups = center->getSubViewByUIMarkupName(QString::fromLatin1("popups"), false);
    DisplayView *vital = center->getSubViewByUIMarkupName(QString::fromLatin1("vitalPopups"), false);
    if (!popups || !vital || popups == content || vital == content ||
        popups->parentView() != center || vital->parentView() != center ||
        !vital->isInFrontOf(popups)) {
        return false;
    }
    DisplayView *parent = content->parentView();
    if (parent != center && parent != popups) return false;

    DisplayView *cluster = nullptr;
    const QList<QObject *> children = reinterpret_cast<QObject *>(popups)->children();
    for (int i = 0; i < children.size(); ++i) {
        QObject *child = children.at(i);
        if (child->inherits("ClusterWindow")) {
            cluster = reinterpret_cast<DisplayView *>(child);
            break;
        }
    }
    if (!cluster) {
        cluster = popups->getSubViewByUIMarkupName(QString::fromLatin1("ClusterWindow"), false);
    }

    const QRect frame = content->relativePositionRect(center);
    const QRect bounds = popups->relativePositionRect(center);
    if (!frame.isValid()) return false;

    if (bounds.contains(frame)) {
        if (!cluster || cluster == content || cluster->parentView() != popups) return false;
        if (parent != popups) {
            content->changeParent(popups);
            content->setFrame(frame.translated(-bounds.topLeft()));
        }
        if (cluster->getNextSibling() != content) content->raise(cluster);
        return content->parentView() == popups && cluster->getNextSibling() == content;
    }

    /* Fullscreen extends outside popups (e.g. y=0..59 over ClusterWindow/StatusBar):
     * place on CenterDisplay immediately above popups and strictly below vitalPopups. */
    if (parent != center) {
        content->changeParent(center);
    }
    content->setFrame(frame);
    if (content->getNextSibling() != vital) content->lower(vital);
    return content->parentView() == center &&
           vital->isInFrontOf(content) &&
           content->isInFrontOf(popups);
}

} // namespace carwith
