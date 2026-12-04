// steer_anim=1 (PGR3_STEER_ANIM=1): the player's steering wheel on screen turns with their own wheel, not with the
// car's front wheels. From the PGR4 port's hooks/steering_anim.cpp, on PGR3's own (session 12).
//
// PGR3 draws it from the front wheels' angle as a fraction of full lock: sub_8228B8E8(state r3, slot r4), a car's
// per-frame render state (+0 the car's index: the car is 0x82552F10 + index x 0x5EB0), stores the steering's angle
// (car+0x5B54, the same as the front steer angle, positive to the right) / the full lock (car+0x2560) at
// state + 12 + slot x 4. The game's steering is speed-sensitive (at full input the fronts reached only about 12% of
// lock at 100-200 km/h in a recorded race) and adds its own corrections, so the wheel on screen turned much less than
// the player's. After the game's function, the player's car gets the input itself: the wheel's position (read every
// 2 ms; its whole range with linear steering, as the fronts then follow it), else the game's processed steering.
// (PGR4 also had to take a smoothing out of the function that poses the wheel and the hands; whether PGR3 smooths it
// there too is to be seen in play.)
#include <cstring>

#include "hooks/telemetry.h"
#include "input/wheel.h"
#include "kernel/imports.h"
#include "log.h"
#include "physics/car_layout.h"
#include "physics/ffb_settings.h"

PPC_FUNC_IMPL(__imp__sub_8228B8E8);

namespace
{
constexpr uint32_t kCars = 0x82552F10, kCarBytes = 0x5EB0;

bool Enabled()
{
    static const bool on = [] {
        const bool input = FfbSettingSteerAnim();
        if (input)
            Log("steering anim: the player's steering wheel follows their input (steer_anim=1)");
        return input;
    }();
    return on;
}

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
} // namespace

PPC_FUNC(sub_8228B8E8)
{
    const uint32_t state = ctx.r3.u32, slot = ctx.r4.u32;
    __imp__sub_8228B8E8(ctx, base);
    if (!Enabled() || slot > 1)
        return;
    const uint32_t car = kCars + LoadBE32(state) * kCarBytes;
    if (car != TelemetryPlayerCar())
        return;
    const WheelInput wheel = WheelRead();
    float input = wheel.present ? (FfbSettingSteerLinear() ? wheel.steerFull : wheel.steer) / 32767.0f
                                : -LoadFloat(car + car_layout::kCtlSteer);
    if (input != input)
        return;
    input = input > 1.0f ? 1.0f : input < -1.0f ? -1.0f : input;
    StoreFloat(state + 12 + slot * 4, input);
}
