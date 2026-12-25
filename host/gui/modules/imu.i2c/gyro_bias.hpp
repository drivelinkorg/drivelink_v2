#pragma once
// The MPU6050's gyro-bias capture on the imu.i2c panel (imu_i2c/D-66): the
// live rates, the bias the device runs, what blocks a capture and the states
// of one. Pure functions, no device calls; the QML side is
// calibration_qml.hpp. Tested by gui_panel_tests.
//
// The action (docs/protocol/imu.md) runs paused for about 1 s, replaces the
// three bias params and marks the configuration for SAVE, or refuses with
// SensorMoving and leaves them.
#include "calibration.hpp"

namespace drivelink::gui::imu_calibration {

inline constexpr const char *kActionBias="calibrate_gyro_bias";

// rad/s, as the device has them.
struct Rates {
    double x=0, y=0, z=0;
    bool operator==(const Rates &) const=default;
};
// gyro.x/y/z of Connection.live; none without all three.
std::optional<Rates> gyroRates(const QVariantMap &live);
// mpu6050.gyro_bias_x/y/z, the running values, from Layout's node map
// (`numberParams`, imu_i2c/D-64); none without all three.
std::optional<Rates> gyroBias(const QVariantMap &node);
// "0.57", in °/s; "—" for none. Never "-0.00".
QString rateText(std::optional<double> radPerSecond);

// Why a capture can't start ("" when it can); `blocked` is the backend's
// reason for the action.
QString captureBlock(const SensorState &, bool capturing, const QString &blocked);

// Running waits for the reply and Confirming for new samples; the rest are
// ends (NoSample still watches).
enum class CapturePhase { Running, Confirming, Done, NoSample, Refused, Uncertain, Ended };
struct Capture {
    QString key;
    CapturePhase phase=CapturePhase::Running;
    QString note;
    NewSamples confirm;
    bool operator==(const Capture &) const=default;
};
// Right after the panel called runAction for `key`.
Capture startCapture(const QString &key, const Outcome &sent);
bool busy(const Capture &);
bool watching(const Capture &); // busy, or NoSample
// One observation of the backend (`View::node_key` is not used: another
// instance's selection ends the capture in the panel). Sends nothing.
Capture advance(Capture, const View &);
// The state Last operation shows: running, ok, info, refused or uncertain.
QString operationState(CapturePhase);

QString capturePhaseName(CapturePhase);
CapturePhase capturePhaseFrom(const QString &);

} // namespace drivelink::gui::imu_calibration
