// Driving inputs a 360 pad doesn't have, from a wheel's bindings (input/wheel.cpp: clutch, handbrake, gear1-gear7 and
// gearr), for the player's car, each only when bound so the game's own controls are untouched otherwise. From the
// PGR4 port's hooks/driver_inputs.cpp (session 12): PGR3's car keeps the same structures as PGR4's, at its own places.
//
// PGR3 (found with watchpoints and a per-step recording, tools/physrec.py): the car step sub_821796B8 runs 600 Hz
// sub-steps; each one updates the four wheels (sub_821801F8), then the gearbox (sub_82173C88) and the engine
// (sub_82173EA0), with dt the sub-step's. The controls the game fills from the pad each frame are at car+0x2670 (as
// PGR4's control block): +4 throttle, +8 brake, +0xC steering (positive left), +0x10 gear up, +0x11 gear down, +0x12
// the handbrake (bytes). The gearbox is at car+0x5B20 (as PGR4's): +0 the engine (rad/s), +0xC its momentum (speed x
// inertia, 0.36 on the tested car), +0x10 how far the clutch is out (a gear change sets it to about 1.2 and the
// engine update counts it down by 5 a second), +0x14 the engagement, +0x1D a latch (set when the gearbox step has
// acted on this frame's presses), +0x1E the gear (signed byte), +0x28 the car.
//
//   Handbrake   On or off in the game: the byte at car+0x2682, which each wheel's update applies to the rear wheels as
//               the car's handbrake torque (car+0x2530) times the sub-step. Analog: for the player's car's wheel
//               updates the byte is set while the lever is past kHandbrakeFrom and the torque scaled by the lever,
//               then both put back.
//   Clutch      The game's own declutch (gearbox +0x10): after the engine update it is held at the pedal's travel or
//               more, so the drive slips and goes, and the engine revs freely by the same share: its speed blended
//               towards a free-revving engine on the throttle (idle to the redline in kFreeRevUp, back in
//               kFreeRevDown, bouncing off the redline), its momentum made to match. Idle and redline rpm are the
//               car's (+0x2588, +0x2610).
//   H-shifter   No gate in the game, which shifts sequentially: when the shifter moves to a gear, the gearbox step gets
//               one press up or down (the control bytes, its latch cleared) each sub-step until the gearbox is in it
//               (needs the game's manual gearbox), then the paddles are free again until the shifter moves. Neutral
//               holds the clutch out, while the car is still in the gear the shifter chose.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>

#include "hooks/telemetry.h"
#include "input/wheel.h"
#include "kernel/imports.h"
#include "log.h"

PPC_FUNC_IMPL(__imp__sub_821801F8);
PPC_FUNC_IMPL(__imp__sub_82173EA0);
PPC_FUNC_IMPL(__imp__sub_82173C88);

namespace
{
constexpr uint32_t kControls = 0x2670, kGearbox = 0x5B20;
constexpr uint32_t kHandbrakeByte = kControls + 0x12, kGearUp = kControls + 0x10, kGearDown = kControls + 0x11;
constexpr uint32_t kHandbrakeTorque = 0x2530, kIdleRpm = 0x2588, kRedlineRpm = 0x2610;
constexpr uint32_t kGbEngine = 0x00, kGbMomentum = 0x0C, kGbDeclutch = 0x10, kGbLatch = 0x1D, kGbGear = 0x1E, kGbCar = 0x28;
constexpr float kHandbrakeFrom = 0.02f;                  // of the lever's travel
constexpr float kFreeRevUp = 0.6f, kFreeRevDown = 1.2f;  // s from idle to the redline and back, flat out and off
constexpr float kRpm = 0.10471976f;                      // rad/s per rpm

std::atomic<int> g_shifterGear{ 0 }; // the shifter's last chosen gear: neutral declutches only while still in it
float g_freeRev = 0, g_inertia = 0.36f;
bool g_freeRevOn = false;

bool PlayerCar(uint32_t car) { return car != 0 && car == TelemetryPlayerCar(); }

float LoadFloat(uint32_t address)
{
    const uint32_t v = LoadBE32(address);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

void StoreFloat(uint32_t address, float f)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    StoreBE32(address, v);
}

void LogOnce(const char* what)
{
    static std::atomic<uint32_t> logged{ 0 };
    const uint32_t bit = what[0] == 'h' ? 1 : what[0] == 'c' ? 2 : 4;
    if (!(logged.fetch_or(bit) & bit))
        Log("driver inputs: %s", what);
}

// How far the clutch is out, 0-1: the pedal, or the shifter in neutral (still in the gear it chose).
float ClutchShare(uint32_t car, const WheelInput& in)
{
    float share = in.clutchBound ? in.clutch / 255.0f : 0.0f;
    if (in.shifterBound && in.shifterGear == 0)
        if (const int chosen = g_shifterGear.load(std::memory_order_relaxed); chosen && chosen == *GuestPtr<int8_t>(car + kGearbox + kGbGear))
            share = 1.0f;
    return share;
}

// The press that moves the gear towards the shifter's (1 up, -1 down, 0 none); current in the gearbox's terms (-1
// reverse). Only after the shifter moves, until the gearbox gets there (or kShifterGiveUp passes).
int ShifterPress(int current)
{
    constexpr auto kShifterGiveUp = std::chrono::seconds(2);
    static int8_t selected = 0;
    static int target = 0;
    static std::chrono::steady_clock::time_point since;
    const WheelInput in = WheelRead();
    if (!in.shifterBound)
        return 0;
    if (in.shifterGear != selected)
    {
        selected = in.shifterGear;
        target = selected; // neutral: nothing to do
        since = std::chrono::steady_clock::now();
        if (target)
        {
            LogOnce("shifter: to the selected gear");
            g_shifterGear.store(target, std::memory_order_relaxed);
        }
    }
    if (!target)
        return 0;
    if (target == current || std::chrono::steady_clock::now() - since > kShifterGiveUp)
    {
        target = 0;
        return 0;
    }
    return target > current ? 1 : -1;
}
} // namespace

// A wheel's update (r3 the wheel, its +304 the car): the handbrake from a bound lever, analog.
PPC_FUNC(sub_821801F8)
{
    const uint32_t car = LoadBE32(ctx.r3.u32 + 304);
    const WheelInput in = PlayerCar(car) ? WheelRead() : WheelInput{};
    if (!in.handbrakeBound)
    {
        __imp__sub_821801F8(ctx, base);
        return;
    }
    LogOnce("handbrake from the bound lever, analog");
    const float lever = in.handbrake / 255.0f;
    const uint8_t byte = *GuestPtr<uint8_t>(car + kHandbrakeByte);
    const float torque = LoadFloat(car + kHandbrakeTorque);
    *GuestPtr<uint8_t>(car + kHandbrakeByte) = lever > kHandbrakeFrom ? 1 : 0;
    StoreFloat(car + kHandbrakeTorque, torque * lever);
    __imp__sub_821801F8(ctx, base);
    StoreFloat(car + kHandbrakeTorque, torque);
    *GuestPtr<uint8_t>(car + kHandbrakeByte) = byte;
}

// The engine update (gearbox r3, sub-step f1): after it, the engine revs freely by how far the clutch is out.
PPC_FUNC(sub_82173EA0)
{
    const uint32_t gearbox = ctx.r3.u32, car = LoadBE32(gearbox + kGbCar);
    const float dt = float(ctx.f1.f64);
    __imp__sub_82173EA0(ctx, base);
    if (!PlayerCar(car) || gearbox != car + kGearbox)
        return;
    const float engine = LoadFloat(gearbox + kGbEngine);
    const float share = ClutchShare(car, WheelRead());
    if (share <= 0.01f)
    {
        // The engine's inertia while the clutch is in (momentum / speed), for the free-revving engine's momentum.
        if (engine > 50.0f)
            if (const float i = LoadFloat(gearbox + kGbMomentum) / engine; i > 0.01f && i < 10.0f)
                g_inertia = i;
        g_freeRevOn = false;
        return;
    }
    LogOnce("clutch: the drive slips and goes, the engine revs freely");
    if (LoadFloat(gearbox + kGbDeclutch) < share)
        StoreFloat(gearbox + kGbDeclutch, share);
    const float idleRpm = LoadFloat(car + kIdleRpm), redlineRpm = LoadFloat(car + kRedlineRpm);
    const float idle = idleRpm > 300.0f && idleRpm < 3000.0f ? idleRpm * kRpm : 94.2f;
    const float redline = redlineRpm > 2000.0f && redlineRpm < 25000.0f ? redlineRpm * kRpm : 837.8f;
    if (!g_freeRevOn)
        g_freeRev = engine, g_freeRevOn = true;
    const float throttle = std::clamp(LoadFloat(car + kControls + 4), 0.0f, 1.0f);
    const float span = redline - idle;
    const float step = dt > 0.0f && dt < 0.1f ? dt : 1.0f / 600.0f;
    g_freeRev += (throttle * span / kFreeRevUp - (1.0f - throttle) * span / kFreeRevDown) * step;
    if (g_freeRev >= redline) // the limiter: a bounce
        g_freeRev = redline * 0.97f;
    g_freeRev = std::clamp(g_freeRev, idle, redline);
    const float revs = engine + (g_freeRev - engine) * share;
    StoreFloat(gearbox + kGbEngine, revs);
    StoreFloat(gearbox + kGbMomentum, revs * g_inertia);
}

// The gearbox step (r3 the gearbox): an H-shifter's gear as presses up or down until the gearbox is in it.
PPC_FUNC(sub_82173C88)
{
    const uint32_t gearbox = ctx.r3.u32, car = LoadBE32(gearbox + kGbCar);
    if (!PlayerCar(car) || gearbox != car + kGearbox)
    {
        __imp__sub_82173C88(ctx, base);
        return;
    }
    const int press = ShifterPress(*GuestPtr<int8_t>(gearbox + kGbGear));
    if (!press)
    {
        __imp__sub_82173C88(ctx, base);
        return;
    }
    const uint8_t up = *GuestPtr<uint8_t>(car + kGearUp), down = *GuestPtr<uint8_t>(car + kGearDown);
    *GuestPtr<uint8_t>(car + kGearUp) = press > 0 ? 1 : 0;
    *GuestPtr<uint8_t>(car + kGearDown) = press < 0 ? 1 : 0;
    *GuestPtr<uint8_t>(gearbox + kGbLatch) = 0;
    __imp__sub_82173C88(ctx, base);
    *GuestPtr<uint8_t>(car + kGearUp) = up;
    *GuestPtr<uint8_t>(car + kGearDown) = down;
}
