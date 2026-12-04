#pragma once
// Where PGR3 keeps a car's state (session 12; the telemetry fields of session 7, hooks/telemetry.cpp, checked against a
// per-step recording of an AI race with tools/physrec.py). Car objects are 0x5EB0 bytes (the player's at 0x82552F10);
// big-endian floats; vectors are 16-byte slots (x, y, z, pad), world frame, y up. Units SI (m, m/s, rad, N, kg).
//
// Checked: the orientation's rows are the car's axes (the body's sideslip, velocity against them, has a median of
// 0.002 rad in normal driving); the angular velocity is rad/s (its up part matches the heading's change, r = 0.997);
// the wheel centre at +0xE0 sits 0.85 m to each side and 1.37 m ahead / 1.15 m behind the car's position on the
// tested car (wheel +0xC0, read before as the hub, is not a position); the steer angle is positive to the right (with
// that sign the front and rear slip angles give the car's sideways force the same way, r = -0.82 and -0.88).
#include <cstdint>

namespace car_layout
{
constexpr uint32_t kAxisLeft = 0x10, kAxisUp = 0x20, kAxisBack = 0x30; // the car moves along -back
constexpr uint32_t kPosition = 0x40, kVelocity = 0xA0, kAngVelocity = 0xB0, kMass = 0xE0;
constexpr uint32_t kSpeed = 0x2340, kAccel = 0x2350;                    // acceleration: world, m/s^2 (spikes on impacts)
constexpr uint32_t kRedlineRpm = 0x2610;
constexpr uint32_t kCtlThrottle = 0x2674, kCtlBrake = 0x2678, kCtlSteer = 0x267C; // the driver's (or AI's) processed
                                                                                   // inputs; steering 1 LEFT .. -1 right
// (Steering's sign from the yaw rate, positive turning right in this frame: left x up = back. The steer angle follows
// the yaw rate with r = +0.72, the processed steering with r = -0.63. hooks/telemetry.cpp's header has it the other
// way round.)
constexpr uint32_t kEngineSpeed = 0x5B20; // rad/s
constexpr uint32_t kGear = 0x5B3E;        // byte

// The wheels: 0 front left, 1 front right, 2 rear left, 3 rear right.
constexpr uint32_t kWheels = 0x55C0, kWheelStride = 0x160;
constexpr uint32_t kWheelSteer = 0x08;   // rad, positive to the right (rears: a fixed toe, +-0.03)
constexpr uint32_t kWheelLoad = 0x14;    // N (0 in the air)
constexpr uint32_t kWheelSpin = 0x34;    // rad/s
constexpr uint32_t kWheelCentre = 0xE0;  // vector, world
constexpr uint32_t Wheel(uint32_t k) { return kWheels + k * kWheelStride; }
}
