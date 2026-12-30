#ifndef CARWITH_VALUES_H
#define CARWITH_VALUES_H

#include <QtCore/QObject>
#include <QtCore/QVariant>

namespace carwith {

QObject *findQtCarValue(const char *name);
QVariant readQtCarValue(const char *name, const char **issue = nullptr);
int readQtCarInt(const char *name, int fallback = -1);
bool readQtCarBool(const char *name, bool fallback = false);
bool writeQtCarBool(const char *name, bool value);

} // namespace carwith

#endif /* CARWITH_VALUES_H */
