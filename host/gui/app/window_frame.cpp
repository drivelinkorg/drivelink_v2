#include "window_frame.hpp"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#ifdef Q_OS_WIN
#include <windows.h>
#include <windowsx.h>
#endif

namespace drivelink::gui {
WindowFrame::WindowFrame(QObject *parent):QObject(parent) {
    if(native()) {qApp->installNativeEventFilter(this);}
}
WindowFrame::~WindowFrame() {
    if(qApp) {qApp->removeNativeEventFilter(this);}
}
// Not on the offscreen platform, which has no window handles.
bool WindowFrame::native() {return QGuiApplication::platformName()=="windows";}
void WindowFrame::setWindow(QQuickWindow *window) {
    if(window==m_window) {return;}
    if(m_window) {m_window->removeEventFilter(this);}
    m_window=window;m_handle=0;
    if(m_window && native()) {
        m_window->installEventFilter(this);
        if(m_window->handle()) {attach();}
    }
    emit windowChanged();
}
bool WindowFrame::eventFilter(QObject *object,QEvent *event) {
    if(object==m_window && event->type()==QEvent::PlatformSurface) {
        // The handle exists and the window isn't shown yet.
        if(static_cast<QPlatformSurfaceEvent *>(event)->surfaceEventType()==QPlatformSurfaceEvent::SurfaceCreated) {attach();}
        else {m_handle=0;}
    }
    return false;
}
void WindowFrame::setMaximizeState(bool hovered,bool pressed) {
    if(hovered==m_hovered && pressed==m_pressed) {return;}
    m_hovered=hovered;m_pressed=pressed;
    emit maximizeStateChanged();
}
#ifdef Q_OS_WIN
// The resize border's thickness, which a maximized window hangs over the screen by.
static LONG frameThickness(HWND window) {
    const UINT dpi=GetDpiForWindow(window);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME,dpi)+GetSystemMetricsForDpi(SM_CXPADDEDBORDER,dpi);
}
// A window that covers the whole screen would keep a hidden taskbar from
// appearing: leaves a pixel at the taskbar's edge.
static void leaveHiddenTaskbar(RECT &client) {
    MONITORINFO monitor{};monitor.cbSize=sizeof(monitor);
    if(!GetMonitorInfoW(MonitorFromRect(&client,MONITOR_DEFAULTTONEAREST),&monitor)) {return;}
    const auto hiddenAt=[&](UINT edge) {
        APPBARDATA bar{};bar.cbSize=sizeof(bar);bar.uEdge=edge;bar.rc=monitor.rcMonitor;
        return SHAppBarMessage(ABM_GETAUTOHIDEBAREX,&bar)!=0;
    };
    if(hiddenAt(ABE_BOTTOM)) {--client.bottom;}
    else if(hiddenAt(ABE_TOP)) {++client.top;}
    else if(hiddenAt(ABE_LEFT)) {++client.left;}
    else if(hiddenAt(ABE_RIGHT)) {--client.right;}
}
void WindowFrame::attach() {
    m_handle=quintptr(m_window->winId());
    // Asks for WM_NCCALCSIZE again, now that it is handled here, and takes the
    // caption's height off the window, so the page keeps its size.
    const HWND window=HWND(m_handle);
    RECT before{},after{},outer{};
    GetClientRect(window,&before);
    const UINT flags=SWP_FRAMECHANGED|SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE;
    SetWindowPos(window,nullptr,0,0,0,0,flags|SWP_NOSIZE);
    GetClientRect(window,&after);GetWindowRect(window,&outer);
    SetWindowPos(window,nullptr,0,0,outer.right-outer.left,outer.bottom-outer.top-(after.bottom-before.bottom),flags);
}
bool WindowFrame::nativeEventFilter(const QByteArray &,void *message,qintptr *result) {
    const auto *msg=static_cast<const MSG *>(message);
    const HWND window=HWND(m_handle);
    if(!window || msg->hwnd!=window) {return false;}
    switch(msg->message) {
    case WM_NCCALCSIZE: {
        if(!msg->wParam) {return false;}
        auto &client=reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam)->rgrc[0];
        const LONG top=client.top;
        DefWindowProcW(window,msg->message,msg->wParam,msg->lParam);
        client.top=top;
        if(IsZoomed(window)) {
            client.top+=frameThickness(window);
            leaveHiddenTaskbar(client);
        }
        *result=0;return true;
    }
    case WM_NCHITTEST: {
        *result=DefWindowProcW(window,msg->message,msg->wParam,msg->lParam);
        if(*result!=HTCLIENT || !m_window) {return true;}
        POINT at{GET_X_LPARAM(msg->lParam),GET_Y_LPARAM(msg->lParam)};
        ScreenToClient(window,&at);
        if(!IsZoomed(window) && at.y<frameThickness(window)) {*result=HTTOP;return true;}
        if(m_maximizeButton && m_maximizeButton->isVisible()) {
            const QPointF scene=QPointF(at.x,at.y)/m_window->devicePixelRatio();
            if(m_maximizeButton->contains(m_maximizeButton->mapFromScene(scene))) {*result=HTMAXBUTTON;}
        }
        return true;
    }
    case WM_NCMOUSEMOVE:
        if(msg->wParam==HTMAXBUTTON) {
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE|TME_NONCLIENT,window,0};
            TrackMouseEvent(&track);
            setMaximizeState(true,m_pressed);
        } else {setMaximizeState(false,false);}
        return false;
    case WM_NCMOUSELEAVE:
        setMaximizeState(false,false);
        return false;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        // The system would draw its own button here. Mouse messages come from
        // the event loop, before their dispatch, where `result` is null.
        if(msg->wParam!=HTMAXBUTTON) {return false;}
        setMaximizeState(true,true);
        return true;
    case WM_NCLBUTTONUP: {
        if(msg->wParam!=HTMAXBUTTON) {return false;}
        const bool clicked=m_pressed;
        setMaximizeState(m_hovered,false);
        if(clicked) {emit maximizeRequested();}
        return true;
    }
    case WM_EXITSIZEMOVE:
        // The state as of the messages read so far: the move has read Esc's press
        // and its release is still queued, however late this runs.
        if(GetKeyState(VK_ESCAPE)&0x8000) {emit escapePressed();}
        return false;
    default:
        return false;
    }
}
#else
void WindowFrame::attach() {}
bool WindowFrame::nativeEventFilter(const QByteArray &,void *,qintptr *) {return false;}
#endif
}
