#pragma once

#include "Processor.h"
#include <QVector>

class ProcessorFactory {
public:
    static const QVector<ProcessorInfo> &infos();
    static const ProcessorInfo *find(const QString &type);
    static std::unique_ptr<Processor> create(const QString &type);
};
