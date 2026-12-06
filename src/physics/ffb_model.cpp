// Force feedback from the handling (ffb_model=physics, the default on wheels; PGR3_FFB=physics|game): the player's car read every physics step
// (60 Hz, on the physics thread, after the game's car step sub_821796B8: hooks/physics_step.cpp) and turned into a
// steering torque for input/wheel.cpp to play instead of the game's own effects. Ported from the PGR4 port's
// physics/ffb_model.cpp (its layers, constants and easing), on PGR3's own car (session 12).
//
// PGR3's car (physics/car_layout.h; hooks/telemetry.cpp, tools/physrec.py):
//   The tyres' forces aren't kept anywhere (the game works them out inside its 600 Hz sub-steps), so each tyre's
//   lateral force is worked out here from its load and its slip angle with a curve fitted to a recorded AI race:
//   F = load x 2.0 x sin(1.7 atan(7 slip)), which gives the car's sideways force (mass x lateral acceleration, summed
//   over the four tyres) with r = 0.94 (3.2 kN rms over a 45 s London race; tools/physrec.py). It peaks at 0.19 rad.
//   The slip angle: the wheel centre's velocity (the body's, plus its spin times the centre's offset) against the
//   wheel's heading, which is the car's forward turned by the wheel's steer angle (positive to the right; the rears
//   have a fixed toe of 0.03 rad).
//
// The layers, each about -1 to 1, positive turning the wheel right:
//   aligning   the front tyres' self-aligning torque: each one's lateral force times a trail that shrinks with its slip
//              angle, gone at kTrailZero: the wheel goes light at the grip limit (understeer).
//   oversteer  the rear axle slipping more than the front, a pull towards opposite lock.
//   follow     in a slide, a spring towards the input that would point the front wheels along their travel.
//   texture    the front tyres' loads against each other, high-passed: kerbs and bumps under one side.
//   impact     a decaying jolt when the body's acceleration spikes (walls, cars).
//   scrub      a tyre past its grip peak, played as a vibration.
// Damping, the low-speed centring spring, the engine's buzz and gear jolts are the wheel thread's (input/wheel.cpp).
// Control: when the game's processed steering and throttle stop following the player's wheel and pedal (the AI after
// the finish, or a pad), the force is only centring until they agree again. PGR3_FFB_ASSUME_CONTROL=1 (testing, with no
// wheel): taken as the player's, so the log shows the layers in an AI race.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "input/wheel.h"
#include "kernel/imports.h"
#include "log.h"
#include "physics/car_layout.h"
#include "physics/ffb_settings.h"

namespace
{
using namespace car_layout;

// The fitted tyre: lateral force / load = kGrip sin(kShape atan(kStiff slip)).
constexpr float kGrip = 2.0f, kShape = 1.7f, kStiff = 7.0f;
constexpr float kPeakSlip = 0.19f;        // rad: where that curve peaks
constexpr float kTrailZero = 0.24f;       // rad: slip where the pneumatic trail is gone (PGR4: 1.27 x its peak)
constexpr float kMechanicalTrail = 0.08f; // caster's share of the trail, kept in a slide
constexpr float kSlideCaster = 0.3f;      // more caster in a slide (PGR4: the wheel follows the slide)
// Calibrated on a recorded AI race (tools/physrec.py) to PGR4's feel: a median of 0.4 at 4-8 m/s^2 of lateral
// acceleration and 0.75 at 12-16 (PGR4's 1.4 / (grip x 0.67) gave 0.45 and 0.9 with PGR3's steeper tyre curve).
constexpr float kAlignScale = 0.9f;
constexpr float kMinSlipSpeed = 2.0f;     // m/s: below this a slip angle means nothing
constexpr float kOversteerFrom = 0.02f, kOversteerFull = 0.15f; // rad
constexpr float kOversteerPull = 0.25f, kOversteerEase = 0.15f; // s
constexpr float kFollowSpring = 1.2f, kFollowMax = 0.8f, kFollowGate = 0.03f; // rad of slide
constexpr float kFollowEase = 0.06f;      // s
constexpr float kSteerPerInputStart = 0.2f; // rad of front steer per unit of the game's input (learnt per car)
// Scrub: past the peak (PGR4's fronts at 0.8 of their peak, rears at 0.6), to full kScrubRange beyond.
constexpr float kFrontPeak = 0.8f * kPeakSlip, kRearPeak = 0.6f * kPeakSlip, kScrubRange = 0.15f;
constexpr float kLoadAverage = 5.0f;      // s
constexpr float kTextureCut = 0.05f;      // s
constexpr float kImpactThreshold = 40.0f, kImpactFull = 250.0f; // m/s^2
constexpr float kImpactDecay = 0.08f;     // s
constexpr float kSteerMismatch = 0.12f, kThrottleMismatch = 0.35f;
constexpr float kLoseControlAfter = 0.4f, kRegainControlAfter = 1.0f; // s
constexpr float kLimiterRevs = 0.985f, kLimiterThrottle = 0.5f;

float SmoothStep(float x)
{
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

struct Vec
{
    float x, y, z;
    Vec operator+(Vec o) const { return { x + o.x, y + o.y, z + o.z }; }
    Vec operator-(Vec o) const { return { x - o.x, y - o.y, z - o.z }; }
    Vec operator*(float k) const { return { x * k, y * k, z * k }; }
    float Dot(Vec o) const { return x * o.x + y * o.y + z * o.z; }
    Vec Cross(Vec o) const { return { y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x }; }
    float Length() const { return std::sqrt(Dot(*this)); }
};

float F(uint32_t address)
{
    const uint32_t v = LoadBE32(address);
    float f;
    memcpy(&f, &v, 4);
    return std::isfinite(f) ? f : 0.0f;
}
Vec V(uint32_t address) { return { F(address), F(address + 4), F(address + 8) }; }

struct Engine
{
    int gear = 0;
    uint32_t shifts = 0;
    bool down = false;
    float maxEngine = 0;
    bool logged = false;
    void Gear(int g)
    {
        if (g != gear && gear != 0 && g != 0)
            shifts++, down = g < gear;
        gear = g;
    }
};

struct State
{
    Engine engine;
    uint32_t car = 0;
    float frontLoad = 0, textureLow = 0, impact = 0, oversteerShare = 0;
    float steerPerInput = kSteerPerInputStart, follow = 0;
    bool control = true;
    float disagree = 0, agree = 0;
    float lo = 1e9f, hi = -1e9f, slip = 0, over = 0, fol = 0; // the last 2 s, for the log
    int steps = 0;
};
State g_state;

bool AssumeControl()
{
    static const bool on = [] {
        const char* v = getenv("PGR3_FFB_ASSUME_CONTROL");
        return v && *v && strcmp(v, "0") != 0;
    }();
    return on;
}
} // namespace

bool FfbPhysicsMode()
{
    static const bool on = [] {
        const bool physics = FfbSettingPhysics();
        Log("ffb: %s", physics ? "from the handling (ffb_model=physics, the default)" : "the game's own (ffb_model=game)");
        return physics;
    }();
    return on;
}

void FfbPhysicsStep(uint32_t car, float dt)
{
    if (!FfbPhysicsMode() || car - 0x82000000u > 0x02000000u || !(dt > 0.0f && dt < 0.1f))
        return;
    const FfbGains g = FfbCurrentGains();
    const float alignGain = g.align, oversteerGain = g.oversteer, textureGain = 0.3f * g.texture, impactGain = 0.5f * g.impact,
                scrubGain = g.scrub, followGain = g.follow;
    State& s = g_state;
    if (s.car != car)
    {
        s = State{};
        s.car = car;
    }

    // Who drives: the game's processed inputs against the wheel's (the game's steering is positive to the left; taken
    // here as positive to the right, as the wheel's).
    const WheelInput in = WheelRead();
    const float gameSteer = -F(car + kCtlSteer), gameThrottle = F(car + kCtlThrottle);
    const bool disagree = !AssumeControl() && (std::fabs(gameSteer - in.steer / 32767.0f) > kSteerMismatch ||
                                               std::fabs(gameThrottle - in.gas / 255.0f) > kThrottleMismatch);
    s.disagree = disagree ? s.disagree + dt : 0.0f;
    s.agree = disagree ? 0.0f : s.agree + dt;
    if (s.control && s.disagree >= kLoseControlAfter)
    {
        s.control = false;
        Log("ffb: the game's inputs no longer follow the wheel (the AI drives, or a pad): centring only");
    }
    else if (!s.control && s.agree >= kRegainControlAfter)
    {
        s.control = true;
        Log("ffb: the player drives again");
    }

    const Vec left = V(car + kAxisLeft), up = V(car + kAxisUp), forward = V(car + kAxisBack) * -1.0f;
    const Vec velocity = V(car + kVelocity), spin = V(car + kAngVelocity), position = V(car + kPosition);
    const float speed = F(car + kSpeed);

    // Each tyre's slip angle (positive: its contact slides to the car's left of where the wheel points, so the tyre
    // pushes the car to the right) and lateral force to the right; the fronts' loads.
    float slip[4], lateral[4], loads[4];
    Vec contactVel[2];
    for (uint32_t k = 0; k < 4; k++)
    {
        const uint32_t w = car + Wheel(k);
        const float steer = -F(w + kWheelSteer); // as an angle to the left
        const float c = std::cos(steer), sn = std::sin(steer);
        const Vec heading = forward * c + left * sn, side = left * c - forward * sn;
        const Vec contact = velocity + spin.Cross(V(w + kWheelCentre) - position);
        const float along = contact.Dot(heading), across = contact.Dot(side);
        slip[k] = std::fabs(along) > kMinSlipSpeed ? std::atan2(across, std::fabs(along)) : 0.0f;
        loads[k] = std::max(0.0f, F(w + kWheelLoad));
        lateral[k] = loads[k] * kGrip * std::sin(kShape * std::atan(kStiff * slip[k]));
        if (k < 2)
            contactVel[k] = contact;
    }
    const float frontLoad = loads[0] + loads[1];
    s.frontLoad = s.frontLoad <= 0 ? std::max(frontLoad, 1000.0f) : s.frontLoad + (frontLoad - s.frontLoad) * (dt / kLoadAverage);

    // Oversteer: the rear's slip beyond the front's, in the direction the rear slides (eased).
    const float frontSlip = (slip[0] + slip[1]) * 0.5f, rearSlip = (slip[2] + slip[3]) * 0.5f;
    const float rearSide = std::copysign(1.0f, rearSlip);
    const float excess = std::fabs(rearSlip) - frontSlip * rearSide;
    s.oversteerShare += (SmoothStep((excess - kOversteerFrom) / (kOversteerFull - kOversteerFrom)) - s.oversteerShare) *
                        std::min(1.0f, dt / kOversteerEase);

    // Aligning: each front's force to the right times its trail pushes the wheel back to the left.
    const float caster = kMechanicalTrail + kSlideCaster * s.oversteerShare;
    float aligning = 0;
    for (uint32_t k = 0; k < 2; k++)
        aligning -= lateral[k] * (std::max(0.0f, 1.0f - std::fabs(slip[k]) / kTrailZero) + caster);
    aligning *= kAlignScale / std::max(s.frontLoad, 1000.0f);

    // Oversteer pulls towards opposite lock: a rear sliding to the left (positive slip) wants steering to the left.
    const float oversteer = -rearSide * s.oversteerShare * kOversteerPull;

    // Follow: the front steer angle (to the right) that would point the fronts along their travel, against the input
    // that gives it (the game's front steer per unit of its input, learnt in calm driving).
    const float frontSteer = 0.5f * (F(car + Wheel(0) + kWheelSteer) + F(car + Wheel(1) + kWheelSteer));
    if (excess < 0.0f && speed > 8.0f && std::fabs(gameSteer) > 0.05f)
    {
        const float rate = frontSteer / gameSteer;
        if (rate > 0.02f && rate < 1.0f)
            s.steerPerInput += (rate - s.steerPerInput) * 0.01f;
    }
    float followTarget = 0;
    if (speed > 10.0f)
    {
        const Vec travel = contactVel[0] + contactVel[1];
        if (travel.Length() > 2.0f * kMinSlipSpeed)
        {
            const float travelSteer = std::atan2(-travel.Dot(left), std::fabs(travel.Dot(forward))); // to the right
            const float travelInput = travelSteer / s.steerPerInput;
            followTarget = std::clamp(kFollowSpring * (travelInput - gameSteer) * SmoothStep(excess / kFollowGate), -kFollowMax, kFollowMax);
        }
    }
    s.follow += (followTarget - s.follow) * std::min(1.0f, dt / kFollowEase);

    // Scrub: the tyre furthest past its peak.
    float past = 0;
    for (uint32_t k = 0; k < 4; k++)
        past = std::max(past, (std::fabs(slip[k]) - (k < 2 ? kFrontPeak : kRearPeak)) / kScrubRange);
    const float scrub = SmoothStep(past);

    // Texture: one side's load against the other's, the slow part taken out.
    const float side = (loads[0] - loads[1]) / std::max(s.frontLoad, 1000.0f);
    s.textureLow += (side - s.textureLow) * std::min(1.0f, dt / kTextureCut);
    const float texture = side - s.textureLow;

    // Impacts: the body's acceleration well past driving, as a jolt the way it pushed the car.
    const Vec accel = V(car + kAccel);
    const float a = accel.Length();
    s.impact *= std::exp(-dt / kImpactDecay);
    if (a > kImpactThreshold)
    {
        const float hit = std::min(1.0f, (a - kImpactThreshold) / (kImpactFull - kImpactThreshold));
        const float sideways = -accel.Dot(left) / a; // to the right
        if (std::fabs(hit * sideways) > std::fabs(s.impact))
            s.impact = hit * sideways;
    }

    // The engine: its speed against the car's redline (rpm), the gear.
    Engine& e = s.engine;
    const float engineSpeed = F(car + kEngineSpeed);
    e.Gear(*GuestPtr<int8_t>(car + kGear));
    e.maxEngine = std::max(e.maxEngine, engineSpeed);
    const float redlineRpm = F(car + kRedlineRpm);
    const float redline = redlineRpm > 2000.0f && redlineRpm < 25000.0f ? redlineRpm * 0.10471976f : std::max(e.maxEngine, 100.0f);
    if (!e.logged && speed > 5.0f)
    {
        e.logged = true;
        Log("ffb: engine redline %.0f rpm, mass %.0f kg", redline * 9.5493f, F(car + kMass));
    }
    const float revs = engineSpeed / redline;

    WheelPhysicsForce out;
    out.control = s.control;
    out.speed = speed;
    out.revs = revs;
    out.limiter = revs >= kLimiterRevs && gameThrottle > kLimiterThrottle;
    out.shifts = e.shifts, out.shiftDown = e.down;
    if (s.control)
    {
        out.aligning = std::clamp(aligning * alignGain, -1.5f, 1.5f);
        out.oversteer = std::clamp(oversteer * oversteerGain, -1.0f, 1.0f);
        out.texture = std::clamp(texture * textureGain, -0.5f, 0.5f);
        out.impact = std::clamp(s.impact * impactGain, -1.0f, 1.0f);
        out.scrub = std::clamp(scrub * scrubGain, 0.0f, 2.0f);
        out.follow = std::clamp(s.follow * followGain, -1.0f, 1.0f);
    }
    WheelPhysicsUpdate(out);

    s.lo = std::min(s.lo, out.aligning), s.hi = std::max(s.hi, out.aligning);
    s.slip = std::max(s.slip, std::max(std::fabs(slip[0]), std::fabs(slip[1]))), s.over = std::max(s.over, std::fabs(out.oversteer)),
    s.fol = std::max(s.fol, std::fabs(out.follow));
    if (++s.steps >= 120)
    {
        Log("ffb: last 2 s: aligning %+.2f..%+.2f, oversteer up to %.2f, follow up to %.2f, front slip up to %.3f rad, front load %.0f N, %.0f km/h, gear %d, revs %.2f%s, %u shifts, steer/input %.3f%s",
            s.lo, s.hi, s.over, s.fol, s.slip, frontLoad, speed * 3.6f, e.gear, revs, out.limiter ? " (limiter)" : "", e.shifts,
            s.steerPerInput, s.control ? "" : ", not in control");
        s.lo = 1e9f, s.hi = -1e9f, s.slip = 0, s.over = 0, s.fol = 0, s.steps = 0;
    }
}
