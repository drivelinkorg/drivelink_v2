#pragma once
#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtQml/qqmlregistration.h>

namespace drivelink::gui {
// Removes the system title bar of the Shell's window; the status bar takes its
// place. On Windows the window keeps its normal style and gives only the
// caption's area to the page, so resizing, Snap, the shadow and the animations
// stay the system's. Elsewhere `native` is false: the Shell asks for a
// frameless window and draws WindowEdges.
class WindowFrame : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickWindow *window READ window WRITE setWindow NOTIFY windowChanged)
    // Windows shows its Snap layouts menu over this item, which then gets no
    // mouse events of its own: maximizeHovered, maximizePressed and
    // maximizeRequested stand in for them.
    Q_PROPERTY(QQuickItem *maximizeButton MEMBER m_maximizeButton NOTIFY maximizeButtonChanged)
    Q_PROPERTY(bool maximizeHovered READ maximizeHovered NOTIFY maximizeStateChanged)
    Q_PROPERTY(bool maximizePressed READ maximizePressed NOTIFY maximizeStateChanged)
    Q_PROPERTY(bool native READ native CONSTANT)
public:
    explicit WindowFrame(QObject *parent=nullptr);
    ~WindowFrame() override;
    QQuickWindow *window() const {return m_window;}
    void setWindow(QQuickWindow *window);
    bool maximizeHovered() const {return m_hovered;}
    bool maximizePressed() const {return m_pressed;}
    static bool native();
    bool eventFilter(QObject *object,QEvent *event) override;
    bool nativeEventFilter(const QByteArray &type,void *message,qintptr *result) override;
signals:
    void windowChanged();
    void maximizeButtonChanged();
    void maximizeStateChanged();
    void maximizeRequested();
    // Esc ended a move or resize: Windows keeps that key press to itself.
    void escapePressed();
private:
    void attach();
    void setMaximizeState(bool hovered,bool pressed);
    QPointer<QQuickWindow> m_window;
    QPointer<QQuickItem> m_maximizeButton;
    quintptr m_handle=0;
    bool m_hovered=false;
    bool m_pressed=false;
};
}
