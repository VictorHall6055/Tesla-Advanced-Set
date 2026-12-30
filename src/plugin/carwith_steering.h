#ifndef CARWITH_STEERING_H
#define CARWITH_STEERING_H

#include <QtCore/QObject>

namespace carwith {

typedef void (*WheelKeyCallback)(void *ctx, int keycode, int action, int rawState);

QObject *installSteeringBridge(QObject *parent, WheelKeyCallback cb, void *ctx);
void setSteeringBridgeActive(QObject *bridge, bool active);

} // namespace carwith

#endif /* CARWITH_STEERING_H */
