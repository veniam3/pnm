#pragma once

#include <QJsonObject>
#include <QString>
#include <QVector>

struct PresetNode {
    QString kind;   // "processor" | "sink" | "source" | "external"
    QString type;   // processor type
    QString title;
    QString role;   // for external: "input" | "output" | "app"
    int channels = 2;
    QJsonObject params;
};

struct PresetEdge {
    int from = 0;
    QString fromChannel = "FL";
    int to = 0;
    QString toChannel = "FL";
};

struct PresetDef {
    QString name;
    QString description;
    QVector<PresetNode> nodes;
    QVector<PresetEdge> edges;
};

QVector<PresetDef> builtinPresets();
const PresetDef *findPreset(const QString &name);
