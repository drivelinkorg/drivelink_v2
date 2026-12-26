#pragma once

#include "safety_keys.hpp"
#include <QTemporaryDir>

class QQmlApplicationEngine;

namespace drivelink::gui {

class PickerDemo {
public:
    bool prepare(QQmlApplicationEngine &engine);
    static bool resize(QQuickWindow &window, const QString &size);
    static bool waitUntilReady(const QQuickWindow &window);

private:
    QTemporaryDir m_directory;
    SafetyKeys m_keys;
};

} // namespace drivelink::gui
