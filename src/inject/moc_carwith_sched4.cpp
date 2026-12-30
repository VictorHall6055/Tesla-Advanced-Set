/****************************************************************************
** Meta object code from reading C++ file 'carwith_sched4.h'
** Created for Qt 4.8.7 (Q_MOC_OUTPUT_REVISION == 63)
*****************************************************************************/

#include "carwith_sched4.h"
#if !defined(Q_MOC_OUTPUT_REVISION)
#error "Missing Q_MOC_OUTPUT_REVISION"
#elif Q_MOC_OUTPUT_REVISION != 63
#error "Expected Qt 4.8.7 Q_MOC_OUTPUT_REVISION == 63"
#endif

QT_BEGIN_MOC_NAMESPACE
static const uint qt_meta_data_CarWithWaker4[] = {
       6,       // revision
       0,       // classname
       0,    0, // classinfo
       1,   14, // methods
       0,    0, // properties
       0,    0, // enums/sets
       0,    0, // constructors
       0,       // flags
       0,       // signalCount

      15,   14,   14,   14, 0x0a,
       0
};

static const char qt_meta_stringdata_CarWithWaker4[] = {
    "CarWithWaker4\0\0attempt()\0"
};

void CarWithWaker4::qt_static_metacall(QObject *_o, QMetaObject::Call _c, int _id, void **_a) {
    if (_c == QMetaObject::InvokeMetaMethod) {
        Q_ASSERT(staticMetaObject.cast(_o));
        CarWithWaker4 *_t = static_cast<CarWithWaker4 *>(_o);
        switch (_id) {
        case 0: _t->attempt(); break;
        default: ;
        }
    }
    Q_UNUSED(_a);
}

const QMetaObjectExtraData CarWithWaker4::staticMetaObjectExtraData = {
    0, qt_static_metacall
};

const QMetaObject CarWithWaker4::staticMetaObject = {
    { &QObject::staticMetaObject, qt_meta_stringdata_CarWithWaker4,
      qt_meta_data_CarWithWaker4, &staticMetaObjectExtraData }
};

#ifdef Q_NO_DATA_RELOCATION
const QMetaObject &CarWithWaker4::getStaticMetaObject() { return staticMetaObject; }
#endif

const QMetaObject *CarWithWaker4::metaObject() const {
    return QObject::d_ptr->metaObject ? QObject::d_ptr->metaObject : &staticMetaObject;
}

void *CarWithWaker4::qt_metacast(const char *_clname) {
    if (!_clname) return 0;
    if (!strcmp(_clname, qt_meta_stringdata_CarWithWaker4))
        return static_cast<void *>(const_cast<CarWithWaker4 *>(this));
    return QObject::qt_metacast(_clname);
}

int CarWithWaker4::qt_metacall(QMetaObject::Call _c, int _id, void **_a) {
    _id = QObject::qt_metacall(_c, _id, _a);
    if (_id < 0) return _id;
    if (_c == QMetaObject::InvokeMetaMethod) {
        if (_id < 1) qt_static_metacall(this, _c, _id, _a);
        _id -= 1;
    }
    return _id;
}
QT_END_MOC_NAMESPACE
