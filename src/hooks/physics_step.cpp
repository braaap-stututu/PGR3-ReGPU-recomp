// The car physics step (session 12, found with hardware watchpoints on the player car's steer angle, velocity and
// position; all three are written on guest thread 2, the physics thread):
//   sub_8217EED0(world, group, dt f1)  loops over a list of cars (objects 0x5EB0 bytes) and steps each with
//   sub_821796B8(car r3, dt f1)        the car's step: splits dt into sub-steps of 600 Hz (dt x 600 at 0x8200203C,
//                                      clamped to 1..10), each updating the four wheels (blocks of 0x160 bytes:
//                                      sub_821801F8 writes their steer angle, sub_8217FB18, sub_8217FFE8), then
//                                      integrates (sub_82179468 writes the position, sub_821839C8 the velocity).
// After the game's step, for the player's car (hooks/telemetry.cpp's, also while the AI drives it):
//   PGR3_PHYSREC=<file>  records the car object each step, raw, to find where the game keeps its physics state
//                        (tools/physrec.py reads it). Header "PGR3PHY1", u32 version, u32 car bytes; then per step
//                        "REC1", u32 step, f32 dt, f64 seconds since the first, u32 car address, the car's bytes.
//   force feedback from the handling (physics/ffb_model.cpp), when ffb_mode=physics.
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "hooks/telemetry.h"
#include "kernel/imports.h"
#include "log.h"

PPC_FUNC_IMPL(__imp__sub_821796B8);

void FfbPhysicsStep(uint32_t car, float dt); // physics/ffb_model.cpp

namespace
{
constexpr uint32_t kCarBytes = 0x5EB0;

void Record(uint32_t car, float dt)
{
    static FILE* file = [] () -> FILE* {
        const char* path = getenv("PGR3_PHYSREC");
        if (!path || !*path)
            return nullptr;
        FILE* f = fopen(path, "wb");
        if (!f)
        {
            Log("physics: can't write %s", path);
            return nullptr;
        }
        setvbuf(f, nullptr, _IOFBF, 1 << 22);
        const uint32_t header[2] = { 1, kCarBytes };
        fwrite("PGR3PHY1", 1, 8, f);
        fwrite(header, 4, 2, f);
        Log("physics: recording the player's car every step to %s", path);
        return f;
    }();
    if (!file)
        return;
    static uint32_t step = 0;
    static const auto start = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    fwrite("REC1", 1, 4, file);
    fwrite(&step, 4, 1, file);
    fwrite(&dt, 4, 1, file);
    fwrite(&seconds, 8, 1, file);
    fwrite(&car, 4, 1, file);
    fwrite(GuestPtr<uint8_t>(car), 1, kCarBytes, file);
    if (++step % 600 == 0)
        fflush(file);
}
} // namespace

PPC_FUNC(sub_821796B8)
{
    const uint32_t car = ctx.r3.u32;
    const float dt = float(ctx.f1.f64);
    __imp__sub_821796B8(ctx, base);
    if (car == 0 || car != TelemetryPlayerCar())
        return;
    static bool logged = false;
    if (!logged)
    {
        logged = true;
        Log("physics: the player's car %08X is stepped with dt %.5f s (sub_821796B8)", car, dt);
    }
    Record(car, dt);
    FfbPhysicsStep(car, dt);
}
