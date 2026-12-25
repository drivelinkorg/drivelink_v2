#include "gyro_bias.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace drivelink::gui::imu_calibration {
namespace {
std::optional<Rates> ratesOf(const QVariantMap &values,const QString &prefix) {
    std::array<double,3> v{};
    for(size_t i=0;i<3;++i) {
        const auto n=values.value(prefix+QLatin1Char("xyz"[i]));
        if(!n.isValid() || n.isNull()) {return std::nullopt;}
        v[i]=n.toDouble();
    }
    return Rates{v[0],v[1],v[2]};
}
struct PhaseText {const char *name,*operation;};
constexpr std::array<PhaseText,7> kPhases{{{"running","running"},{"confirming","running"},{"done","ok"},{"noSample","info"},
                                           {"refused","refused"},{"uncertain","uncertain"},{"ended","uncertain"}}};
}

std::optional<Rates> gyroRates(const QVariantMap &live) {
    QVariantMap by;
    for(const auto &row:live.value(QStringLiteral("signals")).toList()) {
        const auto m=row.toMap();by.insert(m.value(QStringLiteral("name")).toString(),m.value(QStringLiteral("number")));
    }
    return ratesOf(by,QStringLiteral("gyro."));
}

std::optional<Rates> gyroBias(const QVariantMap &node) {
    return ratesOf(node.value(QStringLiteral("numberParams")).toMap(),QStringLiteral("mpu6050.gyro_bias_"));
}

QString rateText(std::optional<double> v) {
    if(!v || !std::isfinite(*v)) {return QStringLiteral("—");}
    const double deg=std::round(*v*180/std::numbers::pi*100)/100;
    return QString::number(deg==0?0.0:deg,'f',2);
}

QString captureBlock(const SensorState &s,bool capturing,const QString &blocked) {
    if(capturing) {return QStringLiteral("Wait for the current operation");}
    if(!blocked.isEmpty()) {return blocked;}
    if(s.state!=SensorKind::Live) {return QStringLiteral("Capture needs live IMU data");}
    return {};
}

Capture startCapture(const QString &key,const Outcome &sent) {
    Capture c;c.key=key;
    if(sent.state==StepState::Running) {c.note=QStringLiteral("Measuring for about 1 s; the sensor loop is paused. Keep the robot still.");}
    else {c.phase=CapturePhase::Refused;c.note=sent.text;}
    return c;
}

bool busy(const Capture &c) {return c.phase==CapturePhase::Running || c.phase==CapturePhase::Confirming;}
bool watching(const Capture &c) {return busy(c) || c.phase==CapturePhase::NoSample;}

Capture advance(Capture c,const View &view) {
    if(c.phase==CapturePhase::Running) {
        const auto o=stepOutcome(c.key,view.results,view.running,view.linked);
        const auto to=[&](CapturePhase phase,const QString &note) {c.phase=phase;c.note=note;return c;};
        switch(o.state) {
        case StepState::Ok:
            c.confirm={view.sensor.sample_count,0,view.now};
            return to(CapturePhase::Confirming,QStringLiteral("Captured; waiting for a new valid sample."));
        case StepState::Refused:return to(CapturePhase::Refused,o.text+QStringLiteral(". The bias is unchanged."));
        case StepState::Uncertain:return to(CapturePhase::Uncertain,o.text+QStringLiteral(" Check the bias before another capture."));
        case StepState::Rebooted:
            return to(CapturePhase::Ended,QStringLiteral("The device rebooted after the capture; the saved bias is what runs now."));
        default:return c;
        }
    }
    if(!watching(c)) {return c;}
    if(!view.linked) {
        c.phase=CapturePhase::NoSample;c.note=QStringLiteral("Captured; the link closed before a new sample arrived.");
    } else if(c.confirm.arrived(view.sensor)) {
        c.phase=CapturePhase::Done;c.note=QStringLiteral("Captured, and the sensor is sampling again. Save keeps the bias after a reboot.");
    } else if(c.phase==CapturePhase::Confirming && c.confirm.late(view.now)) {
        c.phase=CapturePhase::NoSample;c.note=QStringLiteral("Captured, but no new valid sample has arrived yet.");
    }
    return c;
}

QString operationState(CapturePhase p) {return QLatin1String(kPhases[size_t(p)].operation);}
QString capturePhaseName(CapturePhase p) {return QLatin1String(kPhases[size_t(p)].name);}
CapturePhase capturePhaseFrom(const QString &n) {
    const auto it=std::find_if(kPhases.begin(),kPhases.end(),[&](const PhaseText &t){return n==QLatin1String(t.name);});
    return it==kPhases.end()?CapturePhase::Refused:CapturePhase(it-kPhases.begin());
}

} // namespace drivelink::gui::imu_calibration
