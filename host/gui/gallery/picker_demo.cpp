#include "picker_demo.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QRegularExpression>
#include <QThread>

void qml_register_types_DriveLink_Shell();

namespace drivelink::gui {

bool PickerDemo::prepare(QQmlApplicationEngine &engine)
{
    if (!m_directory.isValid()) {
        return false;
    }
    const QDir dir(m_directory.path());
    if (!dir.mkdir("Archive") || !dir.mkdir("Experiments")) {
        return false;
    }
    for (const auto *name : {"example.tune.json", "motor A.tune.json", "réglage #2.tune.json", "notes.txt"}) {
        QFile file(dir.filePath(QString::fromUtf8(name)));
        if (!file.open(QIODevice::WriteOnly) || file.write("{}\n") != 3) {
            return false;
        }
    }

    qml_register_types_DriveLink_Shell();
    engine.rootContext()->setContextProperty("gallerySafetyKeys", &m_keys);
    engine.setInitialProperties({{"demoFolder", QUrl::fromLocalFile(dir.path())}});
    return true;
}

bool PickerDemo::resize(QQuickWindow &window, const QString &size)
{
    const auto match = QRegularExpression(R"(^([0-9]{3,4})x([0-9]{3,4})$)").match(size);
    if (!match.hasMatch()) {
        return false;
    }
    window.resize(match.captured(1).toInt(), match.captured(2).toInt());
    return true;
}

bool PickerDemo::waitUntilReady(const QQuickWindow &window)
{
    QElapsedTimer until;
    until.start();
    while (!window.property("pickerReady").toBool() && until.elapsed() < 10000) {
        QCoreApplication::processEvents();
        QThread::msleep(1);
    }
    return window.property("pickerReady").toBool();
}

} // namespace drivelink::gui
