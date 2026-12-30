#ifndef CARWITH_SCHED4_H
#define CARWITH_SCHED4_H

#include <QtCore/QObject>

class CarWithWaker4 : public QObject {
    Q_OBJECT
public slots:
    void attempt();
};

#endif /* CARWITH_SCHED4_H */
