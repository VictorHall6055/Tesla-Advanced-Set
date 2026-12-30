/*
 * Runtime QtCar DataValue reader for Atom 2026.2.11.
 * Only binds TypedDataValue specializations verified present in Atom binaries
 * (omits ADDWSystemStatusDataValueDataHolder which is absent on 2026.2.11).
 */
#include "carwith_values.h"
#include <QtCore/QString>
#include <dlfcn.h>

class DataValueManager {
public:
    static DataValueManager *instance();
    QObject *findValue(const QString &);
};

class BoolDataValueHolder;
template<class T> class TypedDataValue {
public:
    QVariant variant() const;
};
template<> class TypedDataValue<BoolDataValueHolder> {
public:
    QVariant variant() const;
    void setValue(const bool &);
};

class BoolDataValueHolder;
class ShiftStateDataValueDataHolder;
class AutopilotHandsOnStateDataValueDataHolder;
class DDAWSystemStatusDataValueDataHolder;
class SteeringWheelControlsModeDataValueDataHolder;
class MessageDisplayStateDataValueDataHolder;

namespace VehicleUtils {
bool isGearValid();
}

template<class T, QVariant::Type, T (QVariant::*)(bool *) const> class DataValueRealData;
template<class T, QVariant::Type, T (QVariant::*)(bool *) const> class DataValueNumericData;

namespace carwith {
namespace {
template<class Holder> inline QVariant readHolder(QObject *obj) {
    return reinterpret_cast<const TypedDataValue<Holder> *>(obj)->variant();
}
} // namespace

QObject *findQtCarValue(const char *name) {
    if (!name || !name[0]) return nullptr;
    DataValueManager *mgr = DataValueManager::instance();
    QObject *val = mgr ? mgr->findValue(QString::fromLatin1(name)) : nullptr;
    if (!val) val = static_cast<QObject *>(dlsym(RTLD_DEFAULT, name));
    return val;
}

QVariant readQtCarValue(const char *name, const char **issue) {
    QObject *val = findQtCarValue(name);
    if (issue) *issue = val ? nullptr : "not_found";
    if (!val) return QVariant();
    if (val->inherits("BoolDataValue"))
        return readHolder<BoolDataValueHolder>(val);
    if (val->inherits("RealDataValue"))
        return readHolder<DataValueRealData<double, QVariant::Double, &QVariant::toDouble>>(val);
    if (val->inherits("IntDataValue"))
        return readHolder<DataValueNumericData<int, QVariant::Int, &QVariant::toInt>>(val);
    if (val->inherits("UintDataValue"))
        return readHolder<DataValueNumericData<uint, QVariant::UInt, &QVariant::toUInt>>(val);
    if (val->inherits("ShiftStateDataValue")) {
        if (!VehicleUtils::isGearValid()) return QVariant();
        return readHolder<ShiftStateDataValueDataHolder>(val);
    }
    if (val->inherits("SteeringWheelControlsModeDataValue"))
        return readHolder<SteeringWheelControlsModeDataValueDataHolder>(val);
    if (val->inherits("MessageDisplayStateDataValue"))
        return readHolder<MessageDisplayStateDataValueDataHolder>(val);
    if (val->inherits("AutopilotHandsOnStateDataValue"))
        return readHolder<AutopilotHandsOnStateDataValueDataHolder>(val);
    if (val->inherits("DDAWSystemStatusDataValue"))
        return readHolder<DDAWSystemStatusDataValueDataHolder>(val);
    if (issue) *issue = "unsupported_type";
    return QVariant();
}

int readQtCarInt(const char *name, int fallback) {
    const QVariant v = readQtCarValue(name);
    if (!v.isValid()) return fallback;
    if (v.type() == QVariant::Bool) return v.toBool() ? 1 : 0;
    bool ok = false;
    int r = v.toInt(&ok);
    return ok ? r : fallback;
}

bool readQtCarBool(const char *name, bool fallback) {
    const QVariant v = readQtCarValue(name);
    if (!v.isValid()) return fallback;
    return v.toBool();
}

bool writeQtCarBool(const char *name, bool value) {
    QObject *val = findQtCarValue(name);
    if (!val || !val->inherits("BoolDataValue")) return false;
    reinterpret_cast<TypedDataValue<BoolDataValueHolder> *>(val)->setValue(value);
    return true;
}

} // namespace carwith
