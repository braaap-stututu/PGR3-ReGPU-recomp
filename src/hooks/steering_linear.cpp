// steer_linear=1 (PGR3_STEER_LINEAR=1): the player's front wheels turn with the steering input at a fixed ratio, full
// input full lock, with none of the game's speed-sensitive steering in between. From the PGR4 port's
// hooks/steering_linear.cpp, on PGR3's own steering (session 12).
//
// PGR3's steering: each 600 Hz sub-step of the car step (sub_821796B8), each wheel's update sub_821801F8(wheel, dt)
// sets its steer angle (wheel +40, i.e. car +0x55C8 + k x 0x160: positive to the right). The rears get a fixed toe
// (car+0x2558, 0.03 rad); the fronts get sub_82176078(steering r3 = car+0x5B4C, side r4 = 0 left / 1 right): the
// steering's turn (steering +0, set elsewhere by the game's speed-sensitive controller) as Ackermann angles for the
// two fronts, clamped to the car's full lock (car+0x2560: 0.69 rad on the tested car; steering +12 is the car). At
// full input the game turned the fronts only about 0.085 rad at 100-200 km/h in a recorded AI race (12% of lock).
// Here the player's fronts get the input times the full lock instead, after the game's function (the same angle for
// both: no Ackermann). The ratio: full lock at car_rotation lock to lock, or the wheel's whole range (WheelInput::
// steerFull; input/wheel.cpp puts a bump stop there).
//
// The input: the player's wheel (read every 2 ms) while the game's processed steering (car+0x267C, positive to the
// left) agrees with it (within the last kAgreeFor), so nothing adds a delay; else the game's own (a pad, or the AI
// driving after the finish).
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>

#include "hooks/telemetry.h"
#include "input/wheel.h"
#include "kernel/imports.h"
#include "log.h"
#include "physics/car_layout.h"
#include "physics/ffb_settings.h"

PPC_FUNC_IMPL(__imp__sub_82176078);

namespace
{
constexpr uint32_t kSteering = 0x5B4C;  // the car's steering (sub_82176078's r3)
constexpr uint32_t kFullLock = 0x2560;  // rad
constexpr float kAgree = 0.12f;         // the wheel and the game's steering, of the full range
constexpr auto kAgreeFor = std::chrono::milliseconds(400);

float LoadFloat(uint32_t address)
{
    const uint32_t v = LoadBE32(address);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

bool On()
{
    static const bool on = [] {
        const bool linear = FfbSettingSteerLinear();
        if (linear)
            Log("steering: linear, the player's front wheels turn with the input at a fixed ratio (steer_linear=1)");
        return linear;
    }();
    return on;
}
} // namespace

PPC_FUNC(sub_82176078)
{
    const uint32_t car = ctx.r3.u32 - kSteering;
    __imp__sub_82176078(ctx, base);
    if (car != TelemetryPlayerCar() || car == 0)
        return;
    const float lock = LoadFloat(car + kFullLock);
    static uint32_t loggedCar = 0;
    if (car != loggedCar)
    {
        loggedCar = car;
        Log("steering: player's car %08X: full lock %.3f rad, %.1f degrees at the front wheels", car, lock, lock * 57.29578f);
    }
    if (!On() || !(lock > 0.05f && lock < 1.6f))
        return;
    float input = -LoadFloat(car + car_layout::kCtlSteer); // positive to the right
    if (input != input)
        return;
    static std::chrono::steady_clock::time_point agreed;
    if (const WheelInput wheel = WheelRead(); wheel.present)
    {
        // Agreement on the scaled steering (what the game gets), then the full range used.
        const auto now = std::chrono::steady_clock::now();
        if (std::fabs(wheel.steer / 32767.0f - input) < kAgree)
            agreed = now;
        if (now - agreed < kAgreeFor)
            input = wheel.steerFull / 32767.0f;
    }
    input = input > 1.0f ? 1.0f : input < -1.0f ? -1.0f : input;
    ctx.f1.f64 = double(input * lock);
}
