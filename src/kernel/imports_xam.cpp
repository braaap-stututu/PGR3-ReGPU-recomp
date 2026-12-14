// XAM: users, profiles, system UI, content packages, input, notifications.
// The port runs headless: one signed-in local profile, every system dialog
// answered with its default.
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <vector>

#include "hooks/grid_test.h"
#include "input/wheel.h"
#include "kernel/imports.h"
#include "kernel/runtime.h"
#include "kernel/thread.h"
#include "kernel/vfs.h"
#include "live_switch.h"
#include "loader.h"
#include "quit_prompt.h"
#include "regpu/regpu.h"
#include "settings.h"
#include "zip.h"

#include <windows.h>
#include <Xinput.h>
#pragma comment(lib, "xinput.lib")

namespace
{
// The profile's offline XUID (0xE000...). The saves are signed for their owner, so it is kept in
// the profile folder (profiles\<name>\xuid): a copied, renamed or imported profile stays valid.
// A profile without the file gets the one derived from its name (what every profile had before).
uint64_t Xuid()
{
    static const uint64_t xuid = [] {
        const auto file = ContentDir().parent_path() / "xuid";
        if (FILE* f = _wfopen(file.c_str(), L"r"))
        {
            unsigned long long v = 0;
            const bool ok = fscanf(f, "%llx", &v) == 1 && (v >> 60) == 0xE;
            fclose(f);
            if (ok)
                return uint64_t(v);
        }
        uint64_t h = 0xCBF29CE484222325ull;
        for (char c : GetSettings().profile)
            h = (h ^ uint8_t(c)) * 0x100000001B3ull;
        const uint64_t derived = 0xE000000000000000ull | (h & 0x0000FFFFFFFFFFFFull);
        if (FILE* f = _wfopen(file.c_str(), L"w"))
        {
            fprintf(f, "%016llX\n", (unsigned long long)derived);
            fclose(f);
        }
        return derived;
    }();
    return xuid;
}

// The profile is signed in on the controller that last pressed Start or A when the sign-in guide
// opens (user 0 until then).
std::atomic<uint32_t> g_signedInUser{ 0 }, g_lastActiveUser{ 0 };
bool IsSignedIn(uint32_t u) { return u == g_signedInUser.load(); }
uint32_t SignInMask() { return 1u << g_signedInUser.load(); }

constexpr uint32_t kContentDataSize = 0x134;

// XCONTENT_DATA: deviceId, contentType, displayName[128] (UTF-16 BE), fileName[42].
struct ContentItem
{
    uint32_t type = 0;
    std::u16string displayName;
    std::string fileName;
};

std::filesystem::path ContentTypeDir(uint32_t type)
{
    char t[16];
    snprintf(t, sizeof(t), "%08X", type);
    return ContentDir() / t;
}

// Display names live beside the packages (<fileName>.title, UTF-16 LE), outside what the game sees.
std::filesystem::path TitlePath(uint32_t type, const std::string& fileName) { return ContentTypeDir(type) / (fileName + ".title"); }

struct ListenerObject : KernelObject
{
    ListenerObject() : KernelObject(Kind::Other) {}
    uint64_t mask = 0;
    std::deque<std::pair<uint32_t, uint32_t>> queue; // id, param
};

struct EnumeratorObject : KernelObject
{
    EnumeratorObject() : KernelObject(Kind::Other) {}
    std::vector<ContentItem> items;
    size_t next = 0;
};

std::mutex g_listenerMutex;
}

// Users ------------------------------------------------------------------------

GUEST_EXPORT(XamUserGetSigninState)
{
    Return(ctx, IsSignedIn(ctx.r3.u32) ? 1 : 0); // signed in locally
}

GUEST_EXPORT(XamUserGetXUID)
{
    // (user, type, xuid*)
    if (!IsSignedIn(ctx.r3.u32))
    {
        Return(ctx, X_ERROR_NO_SUCH_USER);
        return;
    }
    StoreBE64(ctx.r5.u32, Xuid());
    Return(ctx, X_ERROR_SUCCESS);
}

GUEST_EXPORT(XamUserGetName)
{
    // (user, buffer, size)
    if (!IsSignedIn(ctx.r3.u32))
    {
        Return(ctx, X_ERROR_NO_SUCH_USER);
        return;
    }
    const char* name = GetSettings().profile.c_str();
    const uint32_t size = ctx.r5.u32;
    if (size)
    {
        strncpy(GuestPtr<char>(ctx.r4.u32), name, size);
        GuestPtr<char>(ctx.r4.u32)[size - 1] = 0;
    }
    Return(ctx, X_ERROR_SUCCESS);
}

GUEST_EXPORT(XamUserCheckPrivilege)
{
    // (user, mask, result*)
    if (!IsSignedIn(ctx.r3.u32))
    {
        StoreIfNonNull(ctx.r5.u32, 0);
        Return(ctx, X_ERROR_NO_SUCH_USER);
        return;
    }
    StoreIfNonNull(ctx.r5.u32, 1);
    Return(ctx, X_ERROR_SUCCESS);
}

GUEST_EXPORT(XamUserGetSigninInfo)
{
    // (user, flags, info*): XUSER_SIGNIN_INFO { u64 xuid, u32 flags, u32 state, u32 guest number,
    // u32 sponsor index, char name[16] }.
    const uint32_t info = ctx.r5.u32;
    if (info)
        memset(GuestPtr(info), 0, 0x20);
    if (!IsSignedIn(ctx.r3.u32))
    {
        Return(ctx, X_ERROR_NO_SUCH_USER);
        return;
    }
    if (info)
    {
        StoreBE64(info, Xuid());
        StoreBE32(info + 8, 0);
        StoreBE32(info + 12, 1); // signed in locally
        strncpy(GuestPtr<char>(info + 16), GetSettings().profile.c_str(), 15);
    }
    Return(ctx, X_ERROR_SUCCESS);
}

GUEST_EXPORT(XamUserAreUsersFriends)
{
    Return(ctx, X_ERROR_NO_SUCH_USER);
}

GUEST_EXPORT(XamUserReadProfileSettings)
{
    // (titleId, user, xuidCount, xuids, settingCount, settingIds*, bufferSize*, buffer, overlapped)
    // Every setting answers its default (the profile has never saved one).
    const uint32_t settingCount = ctx.r7.u32, settingIds = ctx.r8.u32, sizePtr = ctx.r9.u32, buffer = ctx.r10.u32;
    const uint32_t overlapped = StackArg(ctx, 8);
    // XUSER_READ_PROFILE_SETTING_RESULT { u32 count, u32 settings* } then
    // XUSER_PROFILE_SETTING of 0x28 bytes: { u32 source, (pad), u32 user at +8, u32 id at +0x10,
    // XUSER_DATA at +0x18: { u8 type, pad, 8-byte value } }.
    const uint32_t needed = 8 + settingCount * 0x28;
    if (!buffer || LoadBE32(sizePtr) < needed)
    {
        StoreBE32(sizePtr, needed);
        Return(ctx, 122); // ERROR_INSUFFICIENT_BUFFER
        return;
    }
    memset(GuestPtr(buffer), 0, needed);
    StoreBE32(buffer, settingCount);
    StoreBE32(buffer + 4, buffer + 8);
    for (uint32_t i = 0; i < settingCount; i++)
    {
        const uint32_t s = buffer + 8 + i * 0x28;
        const uint32_t id = LoadBE32(settingIds + i * 4);
        // A profile that has never saved a setting answers its default: source 1
        // (X_USER_PROFILE_SETTING_SOURCE_DEFAULT; 0 is "not found"),
        // the type the id's high nibble names (1 int32, 2 int64, 3 double, 4 wstring, 5 float,
        // 6 binary, 7 datetime) and a zero value.
        StoreBE32(s + 0x00, 1);
        StoreBE32(s + 0x08, ctx.r4.u32);
        StoreBE32(s + 0x10, id);
        *GuestPtr<uint8_t>(s + 0x18) = uint8_t((id >> 28) & 0xF);
    }
    if (overlapped)
    {
        CompleteOverlapped(overlapped, X_ERROR_SUCCESS);
        Return(ctx, X_ERROR_IO_PENDING);
        return;
    }
    Return(ctx, X_ERROR_SUCCESS);
}

GUEST_EXPORT(XamUserCreateStatsEnumerator)
{
    Return(ctx, X_ERROR_FUNCTION_FAILED);
}

// System ------------------------------------------------------------------------

GUEST_EXPORT(XGetAVPack) { Return(ctx, 6); }        // HDMI
GUEST_EXPORT(XGetGameRegion) { Return(ctx, 0xFFFF); }
GUEST_EXPORT(XGetLanguage) { Return(ctx, GetSettings().language); } // settings.ini language
GUEST_EXPORT(XamGetSystemVersion) { Return(ctx, 0x20004B07); }
GUEST_EXPORT(XNetLogonGetTitleID) { Return(ctx, g_title.titleId); }

GUEST_EXPORT(XamGetExecutionId)
{
    StoreIfNonNull(ctx.r3.u32, g_title.executionId);
    Return(ctx, X_STATUS_SUCCESS);
}

GUEST_EXPORT(XamAlloc)
{
    // (flags, size, out*)
    const uint32_t address = GuestAlloc(Heap::Virtual, ctx.r4.u32);
    StoreIfNonNull(ctx.r5.u32, address);
    Return(ctx, address ? X_ERROR_SUCCESS : 8);
}

GUEST_EXPORT(XamFree)
{
    GuestFree(ctx.r3.u32);
    Return(ctx, X_ERROR_SUCCESS);
}

GUEST_EXPORT(XamLoaderGetLaunchDataSize)
{
    StoreIfNonNull(ctx.r3.u32, 0);
    Return(ctx, X_ERROR_NOT_FOUND);
}

GUEST_EXPORT(XamLoaderGetLaunchData)
{
    Return(ctx, X_ERROR_NOT_FOUND);
}

GUEST_EXPORT(XamLoaderSetLaunchData)
{
    Return(ctx, X_ERROR_SUCCESS);
}

GUEST_EXPORT(XamLoaderLaunchTitle)
{
    Log("XamLoaderLaunchTitle(\"%s\"): exiting", GuestString(ctx.r3.u32).c_str());
    std::_Exit(0);
}

GUEST_EXPORT(XamLoaderTerminateTitle)
{
    Log("XamLoaderTerminateTitle: exiting");
    std::_Exit(0);
}

// Notifications -----------------------------------------------------------------

namespace
{
std::vector<std::weak_ptr<ListenerObject>> g_listeners;
}

GUEST_EXPORT(XamNotifyCreateListener)
{
    // (areas mask (u64), unknown)
    auto listener = std::make_shared<ListenerObject>();
    listener->mask = ctx.r3.u64;
    // Startup state as a fresh console reports it.
    listener->queue.push_back({ 0x0000000A, SignInMask() }); // XN_SYS_SIGNINCHANGED: the signed-in user
    listener->queue.push_back({ 0x00000009, 0 }); // XN_SYS_UI: hidden
    {
        std::lock_guard lock(g_listenerMutex);
        g_listeners.push_back(listener);
    }
    Return(ctx, CreateHandle(listener));
}

GUEST_EXPORT(XNotifyGetNext)
{
    // (handle, matchId, id*, param*)
    auto object = GetHandle(ctx.r3.u32);
    if (!object)
    {
        Return(ctx, 0);
        return;
    }
    auto& listener = static_cast<ListenerObject&>(*object);
    std::lock_guard lock(g_listenerMutex);
    const uint32_t match = ctx.r4.u32;
    for (auto it = listener.queue.begin(); it != listener.queue.end(); ++it)
    {
        if (match && it->first != match)
            continue;
        StoreIfNonNull(ctx.r5.u32, it->first);
        StoreIfNonNull(ctx.r6.u32, it->second);
        listener.queue.erase(it);
        Return(ctx, 1);
        return;
    }
    Return(ctx, 0);
}

// A notification to every listener whose areas include its area (bits 25-30 of the id, as Xenia's XNotify):
// the media player's XN_XMP_STATECHANGED (0x0A000001, area 5) from src/audio/xmp.cpp.
void BroadcastNotification(uint32_t id, uint32_t param)
{
    const uint64_t area = 1ull << ((id >> 25) & 0x3F);
    std::lock_guard lock(g_listenerMutex);
    for (auto& weak : g_listeners)
        if (auto listener = weak.lock(); listener && (listener->mask & area))
            listener->queue.push_back({ id, param });
}

// System UI: answered at once ------------------------------------------------------

namespace
{
void FinishUi(PPCContext& ctx, uint32_t overlapped, uint32_t result = X_ERROR_SUCCESS)
{
    if (overlapped)
    {
        CompleteOverlapped(overlapped, result);
        Return(ctx, X_ERROR_IO_PENDING);
    }
    else
        Return(ctx, result);
}
}

GUEST_EXPORT(XamShowSigninUI)
{
    // The sign-in guide opens and closes at once, with the profile signed in on the controller that
    // pressed Start or A last.
    g_signedInUser = g_lastActiveUser.load();
    Log("signin: profile signed in on user %u", g_signedInUser.load());
    std::lock_guard lock(g_listenerMutex);
    for (auto& weak : g_listeners)
        if (auto l = weak.lock())
        {
            l->queue.push_back({ 0x00000009, 1 }); // XN_SYS_UI: shown
            l->queue.push_back({ 0x0000000A, SignInMask() }); // XN_SYS_SIGNINCHANGED: the signed-in user
            l->queue.push_back({ 0x00000009, 0 }); // XN_SYS_UI: hidden
        }
    Return(ctx, X_ERROR_SUCCESS);
}
GUEST_EXPORT(XamShowFriendsUI) { Return(ctx, X_ERROR_SUCCESS); }
GUEST_EXPORT(XamShowGamerCardUIForXUID) { Return(ctx, X_ERROR_SUCCESS); }
GUEST_EXPORT(XamShowDirtyDiscErrorUI)
{
    Fatal("the title reported a disc read error (XamShowDirtyDiscErrorUI): check the game files");
}

GUEST_EXPORT(XamShowDeviceSelectorUI)
{
    // (user, contentType, flags, totalRequested (u64, one register), deviceId*, overlapped)
    StoreIfNonNull(ctx.r7.u32, 1); // the hard drive
    FinishUi(ctx, ctx.r8.u32);
}

GUEST_EXPORT(XamShowMessageBoxUI)
{
    // (user, title, text, buttonCount, buttons, focus, flags, result* (r10), overlapped (stack))
    auto wide = [](uint32_t p) {
        std::string out;
        for (uint32_t i = 0; p && i < 512; i++)
        {
            const uint16_t c = __builtin_bswap16(GuestPtr<uint16_t>(p)[i]);
            if (!c)
                break;
            out += c < 0x80 ? char(c) : '?';
        }
        return out;
    };
    std::string text = wide(ctx.r4.u32) + " | " + wide(ctx.r5.u32);
    for (uint32_t b = 0; b < ctx.r6.u32 && b < 4; b++)
        text += " [" + wide(LoadBE32(ctx.r7.u32 + b * 4)) + "]";
    Log("message box: %s", text.c_str());
    StoreIfNonNull(ctx.r10.u32, 0); // result: first button
    FinishUi(ctx, StackArg(ctx, 8));
}

GUEST_EXPORT(XamShowMessageBoxUIEx)
{
    StoreIfNonNull(StackArg(ctx, 8), 0);
    FinishUi(ctx, StackArg(ctx, 9));
}

GUEST_EXPORT(XamShowKeyboardUI)
{
    // (user, flags, default text, title, description, result buffer, max length, overlapped)
    const uint32_t def = ctx.r5.u32, out = ctx.r8.u32, max = ctx.r9.u32;
    if (out && max)
    {
        uint32_t i = 0;
        for (; def && i + 1 < max; i++)
        {
            const uint16_t c = GuestPtr<uint16_t>(def)[i];
            if (!c)
                break;
            GuestPtr<uint16_t>(out)[i] = c;
        }
        GuestPtr<uint16_t>(out)[i] = 0;
    }
    FinishUi(ctx, ctx.r10.u32);
}

// Input ----------------------------------------------------------------------------------

// Racing wheels come first: guest users 0..n-1 are the n wheels DirectInput finds (the wheel, the
// first player's, is user 0; src/input/wheel), each presented as an Xbox 360 Wireless Racing Wheel.
// The other guest users are host XInput pads 0-3 in order. User 0 also takes the keyboard
// (merged with pad 0 or the wheel if one is connected), so the game is playable without
// a controller:
//   W / S        throttle / brake (right / left trigger)
//   A / D        steer (left stick)
//   arrow keys   d-pad (menus)      I/J/K/L   right stick (camera)
//   Enter        A (select)         Backspace B (back)
//   Space        X (handbrake)      Y         Y
//   Q / E        left / right shoulder (gear down / up)
//   Tab          Back (view)        Escape    Start (pause)
//   F4           the quit box (also BACK + START held half a second; src/quit_prompt.cpp)
// PGR3_AUTOSTART taps START + A every 3 s for unattended test runs.
namespace
{
struct PadState
{
    uint16_t buttons = 0;
    uint8_t leftTrigger = 0, rightTrigger = 0;
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
};

bool Key(int vk)
{
    return GetAsyncKeyState(vk) & 0x8000;
}

// Keyboard input only counts while one of this process's windows is in front.
bool GameWindowHasFocus()
{
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

// From the PGR4 port (session 12, with the SDL wheel): the Controls tab's bindings for keys and pads.
// Keys, mouse buttons and controller inputs bound in the launcher's Controls tab (wheel_bindings.ini; from FM2):
// "keyboard/k<virtual key>" (mouse buttons are virtual keys 1-6) and "pad/b<n>", "pad/a<n>[-]" in the standard
// gamepad layout (b0 A ... b6 LT, b7 RT ... b15 D-pad right; a0 left stick X ... a3 right stick Y). A pad input
// with keys bound uses those instead of its default key; one with controller inputs bound takes them from the
// controller instead of its own button. Wheels, pedals and button boxes are read by input/wheel.cpp. Read once at start.
struct PadSource
{
    char kind; // 'b' button, 'a' axis
    int index;
    bool reverse;
};
struct Bound
{
    std::vector<int> keys;
    std::vector<PadSource> pad;
};

const std::map<std::string, Bound>& Bindings()
{
    static const std::map<std::string, Bound> bound = [] {
        std::map<std::string, Bound> m;
        std::ifstream in(UserDir() / "wheel_bindings.ini");
        for (std::string line; std::getline(in, line);)
        {
            const size_t eq = line.find('=');
            if (line.empty() || line[0] == '#' || line[0] == ';' || eq == std::string::npos)
                continue;
            const std::string target = line.substr(0, eq);
            for (size_t at = line.find("keyboard/k", eq); at != std::string::npos; at = line.find("keyboard/k", at + 1))
                if (const int vk = atoi(line.c_str() + at + 10); vk > 0 && vk < 256)
                    m[target].keys.push_back(vk);
            for (size_t at = line.find("pad/", eq); at != std::string::npos; at = line.find("pad/", at + 1))
            {
                const char kind = line[at + 4];
                const int index = atoi(line.c_str() + at + 5);
                const size_t end = line.find(',', at);
                const bool reverse = line[(end == std::string::npos ? line.find_last_not_of(" \r") + 1 : end) - 1] == '-';
                if ((kind == 'b' && index >= 0 && index < 16) || (kind == 'a' && index >= 0 && index < 4))
                    m[target].pad.push_back({ kind, index, reverse });
            }
        }
        if (!m.empty())
            Log("controls: %zu pad inputs bound to keys, mouse or controller (wheel_bindings.ini)", m.size());
        return m;
    }();
    return bound;
}

// The pad input's bound keys if it has any, else its default key, unless another input has that key bound (a key
// does one thing: bound to the throttle, the up arrow no longer also presses D-pad up).
bool Pressed(const char* target, int defaultKey)
{
    const auto& bound = Bindings();
    if (const auto it = bound.find(target); it != bound.end() && !it->second.keys.empty())
        return std::any_of(it->second.keys.begin(), it->second.keys.end(), Key);
    static const std::set<int> taken = [&] {
        std::set<int> keys;
        for (const auto& [name, b] : bound)
            keys.insert(b.keys.begin(), b.keys.end());
        return keys;
    }();
    return defaultKey && !taken.count(defaultKey) && Key(defaultKey);
}

// A controller's inputs as bound (Bindings): each pad input with controller inputs bound is driven by those
// (any of them, the largest for triggers and steering) instead of its own button, stick or trigger.
void RemapPad(PadState& s)
{
    const auto& bound = Bindings();
    if (bound.empty())
        return;
    static const uint16_t kStandard[16] = { XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
        XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, 0, 0, XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START,
        XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB, XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_DOWN,
        XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT };
    const PadState raw = s;
    // A source's value, 0..1 (sticks: -1..1).
    auto value = [&](const PadSource& p) -> float {
        if (p.kind == 'a')
        {
            const int16_t v[4] = { raw.lx, raw.ly, raw.rx, raw.ry };
            return (p.reverse ? -1.0f : 1.0f) * float(v[p.index]) / 32767.0f;
        }
        if (p.index == 6)
            return raw.leftTrigger / 255.0f;
        if (p.index == 7)
            return raw.rightTrigger / 255.0f;
        return (raw.buttons & kStandard[p.index]) ? 1.0f : 0.0f;
    };
    static const std::pair<const char*, uint16_t> buttons[] = { { "a", XINPUT_GAMEPAD_A }, { "b", XINPUT_GAMEPAD_B },
        { "x", XINPUT_GAMEPAD_X }, { "y", XINPUT_GAMEPAD_Y }, { "lb", XINPUT_GAMEPAD_LEFT_SHOULDER },
        { "rb", XINPUT_GAMEPAD_RIGHT_SHOULDER }, { "back", XINPUT_GAMEPAD_BACK }, { "start", XINPUT_GAMEPAD_START },
        { "ls", XINPUT_GAMEPAD_LEFT_THUMB }, { "rs", XINPUT_GAMEPAD_RIGHT_THUMB }, { "up", XINPUT_GAMEPAD_DPAD_UP },
        { "down", XINPUT_GAMEPAD_DPAD_DOWN }, { "left", XINPUT_GAMEPAD_DPAD_LEFT }, { "right", XINPUT_GAMEPAD_DPAD_RIGHT } };
    for (const auto& [target, bit] : buttons)
        if (const auto it = bound.find(target); it != bound.end() && !it->second.pad.empty())
        {
            bool on = false;
            for (const PadSource& p : it->second.pad)
                on |= value(p) >= 0.5f;
            s.buttons = uint16_t((s.buttons & ~bit) | (on ? bit : 0));
        }
    auto trigger = [&](const char* target, uint8_t& out) {
        if (const auto it = bound.find(target); it != bound.end() && !it->second.pad.empty())
        {
            float v = 0;
            for (const PadSource& p : it->second.pad)
                v = std::max(v, std::fabs(value(p)));
            out = uint8_t(std::lround(std::min(v, 1.0f) * 255.0f));
        }
    };
    trigger("throttle", s.rightTrigger);
    trigger("brake", s.leftTrigger);
    // Steering: a bound stick, and buttons for each side.
    float steer = 0;
    bool steerBound = false;
    if (const auto it = bound.find("steer"); it != bound.end() && !it->second.pad.empty())
        for (const PadSource& p : it->second.pad)
            if (p.kind == 'a' && std::fabs(value(p)) > std::fabs(steer))
                steer = value(p), steerBound = true;
    for (const auto& [target, sign] : { std::pair{ "steerleft", -1.0f }, { "steerright", 1.0f } })
        if (const auto it = bound.find(target); it != bound.end())
            for (const PadSource& p : it->second.pad)
                if (value(p) >= 0.5f)
                    steer = sign, steerBound = true; // only while held: the stick steers otherwise
    if (steerBound)
        s.lx = int16_t(std::lround(std::clamp(steer, -1.0f, 1.0f) * 32767.0f));
    // The right stick's directions, by button (only while held, like steering).
    for (const auto& [target, axis, value16] : { std::tuple{ "lookleft", &s.rx, int16_t(-32767) }, { "lookright", &s.rx, int16_t(32767) },
             { "lookdown", &s.ry, int16_t(-32767) }, { "lookup", &s.ry, int16_t(32767) } })
        if (const auto it = bound.find(target); it != bound.end())
            for (const PadSource& p : it->second.pad)
                if (value(p) >= 0.5f)
                    *axis = value16;
}

void AddKeyboard(PadState& s)
{
    if (!GameWindowHasFocus())
        return;
    struct Map
    {
        const char* target;
        int vk;
        uint16_t button;
    };
    static const Map buttons[] = {
        { "up", VK_UP, XINPUT_GAMEPAD_DPAD_UP }, { "down", VK_DOWN, XINPUT_GAMEPAD_DPAD_DOWN },
        { "left", VK_LEFT, XINPUT_GAMEPAD_DPAD_LEFT }, { "right", VK_RIGHT, XINPUT_GAMEPAD_DPAD_RIGHT },
        { "start", VK_ESCAPE, XINPUT_GAMEPAD_START }, { "back", VK_TAB, XINPUT_GAMEPAD_BACK },
        { "lb", 'Q', XINPUT_GAMEPAD_LEFT_SHOULDER }, { "rb", 'E', XINPUT_GAMEPAD_RIGHT_SHOULDER },
        { "a", VK_RETURN, XINPUT_GAMEPAD_A }, { "b", VK_BACK, XINPUT_GAMEPAD_B }, { "x", VK_SPACE, XINPUT_GAMEPAD_X },
        { "y", 'Y', XINPUT_GAMEPAD_Y }, { "ls", 0, XINPUT_GAMEPAD_LEFT_THUMB }, { "rs", 0, XINPUT_GAMEPAD_RIGHT_THUMB },
    };
    for (const Map& m : buttons)
        if (Pressed(m.target, m.vk))
            s.buttons |= m.button;
    if (Pressed("throttle", 'W'))
        s.rightTrigger = 255;
    if (Pressed("brake", 'S'))
        s.leftTrigger = 255;
    if (const bool l = Pressed("steerleft", 'A'), r = Pressed("steerright", 'D'); l != r)
        s.lx = l ? -32767 : 32767;
    if (const bool l = Pressed("lookleft", 'J'), r = Pressed("lookright", 'L'); l != r)
        s.rx = l ? -32767 : 32767;
    if (const bool u = Pressed("lookup", 'I'), d = Pressed("lookdown", 'K'); u != d)
        s.ry = d ? -32767 : 32767;
}

// Player 1's controller: its place among the connected ones (the XInput slots, then SDL's pads). The keyboard, the
// wheel and the profile are player 1's, so a pad Windows put in another slot (a virtual pad or a sleeping one holds
// slot 0) worked on the "press any button" screens only (GitHub issue 8). The first pad used becomes player 1's and
// changes places with the one there (ClaimPlayerOne).
std::atomic<uint32_t> g_playerOnePad{ 0 };

uint32_t PadPlace(uint32_t user)
{
    const uint32_t one = g_playerOnePad.load(std::memory_order_relaxed);
    return user == 0 ? one : user == one ? 0 : user;
}

// The host XInput pad at a controller's place (-1: none). A racing wheel adds to player 1's (src/input/wheel.cpp, SDL).
int XInputIndex(uint32_t place)
{
    return place < XUSER_MAX_COUNT ? int(place) : -1;
}

// XInputGetState for a slot with no pad enumerates the devices every call (CM_Get_Device_Interface_List: ~2% of the
// game's main thread in a race, the game reads every user each frame; session 4). An empty slot is asked again once
// a second, so a pad plugged in shows up within that. PGR3_XINPUT_POLL_ALWAYS=1 (live): every call, as before.
std::atomic<int64_t> g_padEmptyUntil[XUSER_MAX_COUNT];
bool PadSlotKnownEmpty(int pad)
{
    static LiveSwitch always("PGR3_XINPUT_POLL_ALWAYS");
    return !always && GetTickCount64() < uint64_t(g_padEmptyUntil[pad].load(std::memory_order_relaxed));
}
DWORD CachedXInputGetState(int pad, XINPUT_STATE* x)
{
    if (PadSlotKnownEmpty(pad))
        return ERROR_DEVICE_NOT_CONNECTED;
    const DWORD r = XInputGetState(DWORD(pad), x);
    g_padEmptyUntil[pad].store(r == ERROR_DEVICE_NOT_CONNECTED ? int64_t(GetTickCount64() + 1000) : 0, std::memory_order_relaxed);
    return r;
}

// Controllers XInput doesn't see (DualSense, DualShock 4, Switch Pro and other DirectInput pads, through SDL's gamepad
// mapping: src/input/wheel.cpp) are the players after the connected XInput pads, in the order they connected.
int XInputPadsConnected()
{
    int n = 0;
    XINPUT_STATE x{};
    for (int pad = 0; pad < XUSER_MAX_COUNT; pad++)
        n += CachedXInputGetState(pad, &x) == ERROR_SUCCESS;
    return n;
}

// The controller at a place, as it is (false: none).
bool ReadPlace(uint32_t place, PadState& s)
{
    XINPUT_STATE x{};
    if (const int pad = XInputIndex(place); pad >= 0 && CachedXInputGetState(pad, &x) == ERROR_SUCCESS)
    {
        s.buttons = x.Gamepad.wButtons; // same bit layout as the 360
        s.leftTrigger = x.Gamepad.bLeftTrigger;
        s.rightTrigger = x.Gamepad.bRightTrigger;
        s.lx = x.Gamepad.sThumbLX;
        s.ly = x.Gamepad.sThumbLY;
        s.rx = x.Gamepad.sThumbRX;
        s.ry = x.Gamepad.sThumbRY;
        return true;
    }
    if (const int sdl = int(place) - XInputPadsConnected(); place < XUSER_MAX_COUNT && sdl >= 0)
        if (const GamepadInput g = GamepadRead(uint32_t(sdl)); g.present)
        {
            s.buttons = g.buttons;
            s.leftTrigger = g.leftTrigger;
            s.rightTrigger = g.rightTrigger;
            s.lx = g.lx, s.ly = g.ly, s.rx = g.rx, s.ry = g.ry;
            return true;
        }
    return false;
}

// Until player 1's controller has been used (a button pressed), and again once it is unplugged, the first one a button
// is pressed on becomes player 1's. A second player's pad keeps its own place after that.
// PGR3_FIXED_PAD_SLOTS=1 (live): XInput slot 0 is always player 1, as before.
void ClaimPlayerOne()
{
    static LiveSwitch fixed("PGR3_FIXED_PAD_SLOTS");
    static std::mutex mutex;
    static bool used = false;
    std::lock_guard lock(mutex);
    if (fixed)
    {
        g_playerOnePad = 0;
        used = false;
        return;
    }
    const uint32_t one = g_playerOnePad.load();
    PadState s{};
    if (ReadPlace(one, s))
    {
        if (used || s.buttons)
        {
            used = true;
            return;
        }
    }
    for (uint32_t place = 0; place < XUSER_MAX_COUNT; place++)
        if (PadState p{}; place != one && ReadPlace(place, p) && p.buttons)
        {
            g_playerOnePad = place;
            used = true;
            Log("input: the controller in place %u is player 1's (%d XInput pads connected)", place, XInputPadsConnected());
            return;
        }
}

// Returns false if nothing is connected for this user. gameRead: the game reads the state (not its
// capabilities or vibration), which moves a wheel's H-pattern gear request on.
bool ReadPad(uint32_t user, PadState& s, bool gameRead = true)
{
    if (gameRead)
        ClaimPlayerOne();
    bool connected = ReadPlace(PadPlace(user), s);
    if (connected)
        RemapPad(s); // the Controls tab's pad bindings (wheel_bindings.ini)
    if (user == 0)
    {
        connected = true;
        AddKeyboard(s);
        // A racing wheel (src/input/wheel.cpp): its steering replaces the left stick's X, its pedals and buttons add
        // to the pad's.
        if (const WheelInput w = WheelRead(); w.present)
        {
            s.lx = w.steer;
            s.leftTrigger = std::max(s.leftTrigger, w.brake);
            s.rightTrigger = std::max(s.rightTrigger, w.gas);
            s.buttons |= w.buttons;
        }
        s.buttons |= GridTestButtons(); // grid_test=1: A/START presses from boot to the race build (src/hooks/grid_test.cpp)
        static LiveSwitch autoStart("PGR3_AUTOSTART");
        static const auto start = Clock::now();
        // PGR3_INPUT_SCRIPT="7:START,10:A,14:RIGHT,...": press each button for
        // 150 ms at that many seconds after boot (repro runs).
        static const std::vector<std::pair<double, uint16_t>> script = [] {
            std::vector<std::pair<double, uint16_t>> v;
            static const std::pair<const char*, uint16_t> names[] = { { "A", XINPUT_GAMEPAD_A }, { "B", XINPUT_GAMEPAD_B },
                { "X", XINPUT_GAMEPAD_X }, { "Y", XINPUT_GAMEPAD_Y }, { "START", XINPUT_GAMEPAD_START }, { "BACK", XINPUT_GAMEPAD_BACK },
                { "UP", XINPUT_GAMEPAD_DPAD_UP }, { "DOWN", XINPUT_GAMEPAD_DPAD_DOWN }, { "LEFT", XINPUT_GAMEPAD_DPAD_LEFT },
                { "RIGHT", XINPUT_GAMEPAD_DPAD_RIGHT }, { "LB", XINPUT_GAMEPAD_LEFT_SHOULDER }, { "RB", XINPUT_GAMEPAD_RIGHT_SHOULDER } };
            const char* s = getenv("PGR3_INPUT_SCRIPT");
            while (s && *s)
            {
                char* end;
                const double t = strtod(s, &end);
                if (*end != ':')
                    break;
                const char* name = end + 1;
                size_t len = strcspn(name, ",");
                if (len == 2 && strncmp(name, "RT", 2) == 0) // "45:RT": right trigger held from 45 s on
                    v.emplace_back(t, 0xFFFF);
                for (auto& [n, b] : names)
                    if (strlen(n) == len && strncmp(n, name, len) == 0)
                        v.emplace_back(t, b);
                s = name + len + (name[len] == ',' ? 1 : 0);
            }
            return v;
        }();
        // PGR3_TOUR=<steps>: hands-off route through the menus and races (shader tour).
        // Steps (comma separated): a button name (A, B, X, Y, START, BACK, UP, DOWN, LEFT,
        // RIGHT, LB, RB), "WAIT:<seconds>", "IDLE" (wait until the renderer has no compile
        // running; at least 2 s), "RT:<seconds>" (hold the right trigger), "QUIT" (save
        // caches and exit). Each button press lasts 150 ms followed by a 600 ms gap.
        {
            // quick_race=1 (settings.ini, launcher "Start in a quick race", PGR3_QUICK_RACE=1) without PGR3_TOUR: the route
            // title > Free Play > Quick Race > manufacturer, car, track, assists & difficulty > race (session 17: reached
            // the race ~55 s after launch with the intro skipped; generous gaps, as the presses are timed).
            static const char* tourEnv = getenv("PGR3_TOUR") ? getenv("PGR3_TOUR")
                : GetSettings().quickRace ? "WAIT:10,START,WAIT:8,DOWN,WAIT:1,A,WAIT:3,A,WAIT:4,A,WAIT:4,A,WAIT:4,A,WAIT:4,A,WAIT:4,A,WAIT:4,A"
                : nullptr;
            struct Tour
            {
                std::vector<std::string> steps;
                size_t index = 0;
                Clock::time_point stepStart{};
                bool started = false;
                std::string Step() const { return index < steps.size() ? steps[index] : std::string(); }
            };
            static Tour tour = [&] {
                Tour t;
                for (const char* p = tourEnv ? tourEnv : ""; p && *p;)
                {
                    const size_t len = strcspn(p, ",");
                    if (len)
                        t.steps.emplace_back(p, len);
                    p += len + (p[len] == ',' ? 1 : 0);
                }
                return t;
            }();
            static std::mutex tourMutex;
            if (!tour.steps.empty())
            {
                std::lock_guard lock(tourMutex);
                const auto now = Clock::now();
                if (!tour.started)
                {
                    tour.started = true;
                    tour.stepStart = now;
                }
                static const std::pair<const char*, uint16_t> names[] = { { "A", XINPUT_GAMEPAD_A }, { "B", XINPUT_GAMEPAD_B },
                    { "X", XINPUT_GAMEPAD_X }, { "Y", XINPUT_GAMEPAD_Y }, { "START", XINPUT_GAMEPAD_START }, { "BACK", XINPUT_GAMEPAD_BACK },
                    { "UP", XINPUT_GAMEPAD_DPAD_UP }, { "DOWN", XINPUT_GAMEPAD_DPAD_DOWN }, { "LEFT", XINPUT_GAMEPAD_DPAD_LEFT },
                    { "RIGHT", XINPUT_GAMEPAD_DPAD_RIGHT }, { "LB", XINPUT_GAMEPAD_LEFT_SHOULDER }, { "RB", XINPUT_GAMEPAD_RIGHT_SHOULDER } };
                const double elapsed = std::chrono::duration<double>(now - tour.stepStart).count();
                const std::string step = tour.Step();
                bool advance = false;
                if (step.empty() || step == "QUIT")
                {
                    if (step == "QUIT")
                    {
                        // (FM4's benchmark report needs its vendored ReGPU's Benchmark* API; upstream has none.)
                        regpu::SaveCaches();
                        Log("tour: finished, caches saved");
                        fflush(nullptr);
                        ExitProcess(0);
                    }
                }
                else if (step.rfind("WAIT:", 0) == 0)
                    advance = elapsed >= atof(step.c_str() + 5);
                else if (step == "IDLE")
                {
                    advance = elapsed >= 2.0; // (FM4: && regpu::CompileIdle(), not in upstream ReGPU)
                }
                else if (step.rfind("RT:", 0) == 0)
                {
                    s.rightTrigger = 255;
                    advance = elapsed >= atof(step.c_str() + 3);
                }
                else if (step.rfind("LS:", 0) == 0 || step.rfind("RS:", 0) == 0)
                {
                    // "LS:2" / "RS:2": left stick up / right stick right, held that long (moves Photo Mode's camera)
                    (step[0] == 'L' ? s.ly : s.rx) = 24000;
                    advance = elapsed >= atof(step.c_str() + 3);
                }
                else
                {
                    for (auto& [n, b] : names)
                        if (step == n && elapsed < 0.15)
                            s.buttons |= b;
                    advance = elapsed >= 0.75;
                }
                if (advance)
                {
                    tour.index++;
                    tour.stepStart = now;
                    Log("tour: step %zu/%zu %s", tour.index, tour.steps.size(), tour.Step().c_str());
                }
            }
        }
        if (!script.empty())
        {
            const double now = std::chrono::duration<double>(Clock::now() - start).count();
            for (auto& [t, b] : script)
                if (b == 0xFFFF)
                {
                    if (now >= t)
                        s.rightTrigger = 255;
                }
                else if (now >= t && now < t + 0.15)
                    s.buttons |= b;
        }
        if (autoStart)
        {
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
            if (ms % 3000 > 2800)
                s.buttons |= XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_A;
        }
        // PGR3_RECORD_INPUT=<file>: write player 1's input (pad and keyboard) as it changes, with
        // the time since boot. PGR3_REPLAY_INPUT=<file> plays such a recording back instead of the
        // live input (then holds its last state; PGR3_REPLAY_EXIT=<seconds> quits that long after
        // its end), so a route to a rendering bug can be repeated without a person.
        {
            const double now = std::chrono::duration<double>(Clock::now() - start).count();
            static FILE* record = getenv("PGR3_RECORD_INPUT") ? fopen(getenv("PGR3_RECORD_INPUT"), "w") : nullptr;
            struct Sample
            {
                double t;
                PadState p;
            };
            static const std::vector<Sample> replay = [] {
                std::vector<Sample> v;
                if (FILE* f = getenv("PGR3_REPLAY_INPUT") ? fopen(getenv("PGR3_REPLAY_INPUT"), "r") : nullptr)
                {
                    Sample x;
                    int b, lt, rt, lx, ly, rx, ry;
                    while (fscanf(f, "%lf %x %d %d %d %d %d %d", &x.t, &b, &lt, &rt, &lx, &ly, &rx, &ry) == 8)
                    {
                        x.p.buttons = uint16_t(b);
                        x.p.leftTrigger = uint8_t(lt);
                        x.p.rightTrigger = uint8_t(rt);
                        x.p.lx = int16_t(lx), x.p.ly = int16_t(ly), x.p.rx = int16_t(rx), x.p.ry = int16_t(ry);
                        v.push_back(x);
                    }
                    fclose(f);
                    Log("input: replaying %zu changes over %.1f s", v.size(), v.empty() ? 0.0 : v.back().t);
                }
                return v;
            }();
            if (!replay.empty())
            {
                size_t i = 0;
                while (i + 1 < replay.size() && replay[i + 1].t <= now)
                    i++;
                s = now >= replay[0].t ? replay[i].p : PadState{};
                static const double exitAfter = getenv("PGR3_REPLAY_EXIT") ? atof(getenv("PGR3_REPLAY_EXIT")) : -1;
                if (exitAfter >= 0 && now > replay.back().t + exitAfter)
                {
                    Log("input: replay finished");
                    regpu::SaveCaches();
                    fflush(nullptr);
                    ExitProcess(0);
                }
            }
            else if (record)
            {
                static PadState last{};
                static bool first = true;
                if (first || memcmp(&last, &s, sizeof(s)) != 0)
                {
                    fprintf(record, "%.3f %04X %u %u %d %d %d %d\n", now, s.buttons, s.leftTrigger, s.rightTrigger, s.lx, s.ly, s.rx, s.ry);
                    fflush(record);
                    last = s;
                    first = false;
                }
            }
        }
    }
    // The debug server's input (ReGPU, REGPU_DEBUG=1) on top of everything else.
    if (regpu::DebugPad d; user == 0 && regpu::DebugPadState(d))
    {
        connected = true;
        s.buttons |= d.buttons;
        if (d.triggers)
            s.leftTrigger = d.leftTrigger, s.rightTrigger = d.rightTrigger;
        if (d.sticks)
            s.lx = d.lx, s.ly = d.ly, s.rx = d.rx, s.ry = d.ry;
    }
    // The quit box (F4, or BACK + START held; src/quit_prompt.cpp) has the input while it is open.
    if (connected && gameRead && QuitPromptInput(user, s.buttons))
        s = PadState{};
    if (connected && (s.buttons & (XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_A)))
        g_lastActiveUser = user;
    // VR (session 38): both stick clicks held for a second recentre the headset (regpu::vr::Recentre; F8 does it too).
    if (connected && gameRead && user < 4 && getenv("REGPU_VR"))
    {
        static Clock::time_point heldSince[4]{};
        static bool done[4] = {};
        constexpr uint16_t both = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB;
        if ((s.buttons & both) == both)
        {
            if (heldSince[user] == Clock::time_point{})
                heldSince[user] = Clock::now();
            else if (!done[user] && Clock::now() - heldSince[user] > std::chrono::seconds(1))
            {
                done[user] = true;
                regpu::vr::Recentre();
                Log("vr: recentre (both stick clicks held)");
            }
        }
        else
            heldSince[user] = {}, done[user] = false;
    }
    return connected;
}
}

// XINPUT_CAPABILITIES for a user: type, subtype, flags (BE16), the gamepad's ranges (XINPUT_GAMEPAD at
// +4), the motors (+16). XamInputGetCapabilities and XamInputGetCapabilitiesEx.
static uint32_t InputCapabilities(uint32_t user, uint32_t caps)
{
    // A racing wheel on player 1 (src/input/wheel.cpp, SDL) answers as the Xbox 360 Wireless Racing Wheel: SubType 2;
    // force feedback when the wheel has it, so the game drives it through the XInputdFF calls (imports_ff.cpp). The
    // steering is the 360 wheel's 270 degrees (wheel.cpp scales the wheel's rotation to it). wheel_report_ffb=0 hides
    // the force feedback.
    if (user == 0 && WheelRead().present)
    {
        const bool ffb = WheelHasForceFeedback() && GetSettings().Extra("wheel_report_ffb") != "0";
        // What the game was told: the first answers and every change (the wheel is found on its own thread).
        static std::atomic<uint32_t> calls{ 0 }, lastAnswer{ ~0u };
        if (const uint32_t n = calls++; n < 5 || lastAnswer.exchange(ffb ? 3u : 2u) != (ffb ? 3u : 2u))
            Log("xam: XamInputGetCapabilities(user 0) #%u: a wheel, force feedback %s", n, ffb ? "on" : "off");
        memset(GuestPtr(caps), 0, 0x14);
        *GuestPtr<uint8_t>(caps + 0) = 1; // XINPUT_DEVTYPE_GAMEPAD
        *GuestPtr<uint8_t>(caps + 1) = 2; // XINPUT_DEVSUBTYPE_WHEEL
        *GuestPtr<uint16_t>(caps + 2) = __builtin_bswap16(uint16_t(0x0002 | (ffb ? 0x0001 : 0))); // wireless (| FFB)
        *GuestPtr<uint16_t>(caps + 4) = __builtin_bswap16(0xF3FF);
        *GuestPtr<uint8_t>(caps + 6) = 0xFF;
        *GuestPtr<uint8_t>(caps + 7) = 0xFF;
        *GuestPtr<uint16_t>(caps + 8) = __builtin_bswap16(uint16_t(0x7FFF));
        *GuestPtr<uint16_t>(caps + 16) = 0xFFFF;
        *GuestPtr<uint16_t>(caps + 18) = 0xFFFF;
        return X_ERROR_SUCCESS;
    }
    PadState s;
    if (!ReadPad(user, s, false))
        return X_ERROR_DEVICE_NOT_CONNECTED;
    memset(GuestPtr(caps), 0, 0x14);
    *GuestPtr<uint8_t>(caps + 0) = 1; // XINPUT_DEVTYPE_GAMEPAD
    *GuestPtr<uint8_t>(caps + 1) = 1; // XINPUT_DEVSUBTYPE_GAMEPAD
    return X_ERROR_SUCCESS;
}

GUEST_EXPORT(XamInputGetCapabilities)
{
    // (user, flags, XINPUT_CAPABILITIES*)
    Return(ctx, InputCapabilities(ctx.r3.u32, ctx.r5.u32));
}

GUEST_EXPORT(XamInputGetCapabilitiesEx)
{
    // (version, user, flags, XINPUT_CAPABILITIES*): as XamInputGetCapabilities.
    Return(ctx, InputCapabilities(ctx.r4.u32, ctx.r6.u32));
}

GUEST_EXPORT(XamUserGetDeviceContext)
{
    // (user, unknown, context*): the handle the game passes to the XInputdFF calls (imports_ff.cpp),
    // which play on every wheel whatever it is. Zero, and success for user 0 (and 0xFF), as Xenia
    // answers and FH1 played its force feedback with.
    StoreIfNonNull(ctx.r5.u32, 0);
    const uint32_t user = ctx.r3.u32;
    Return(ctx, !user || (user & 0xFF) == 0xFF ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED);
}

GUEST_EXPORT(XamInputGetState)
{
    // (user, flags, XINPUT_STATE*): packet, buttons, triggers, sticks (big-endian).
    PadState s;
    if (!ReadPad(ctx.r3.u32, s))
    {
        Return(ctx, X_ERROR_DEVICE_NOT_CONNECTED);
        return;
    }
    // PGR3_LOOK_BACK_AT=<seconds>: from then on the right stick is held down (the chase camera
    // looks back at the car's front), over a replay too: for captures of the bonnet.
    if (static const double lookBack = getenv("PGR3_LOOK_BACK_AT") ? atof(getenv("PGR3_LOOK_BACK_AT")) : 0; lookBack > 0)
    {
        static const auto start = std::chrono::steady_clock::now();
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() >= lookBack)
            s.ry = -32767;
    }
    static std::atomic<uint32_t> packet{ 0 };
    const uint32_t state = ctx.r5.u32;
    StoreBE32(state, ++packet);
    *GuestPtr<uint16_t>(state + 4) = __builtin_bswap16(s.buttons);
    *GuestPtr<uint8_t>(state + 6) = s.leftTrigger;
    *GuestPtr<uint8_t>(state + 7) = s.rightTrigger;
    *GuestPtr<uint16_t>(state + 8) = __builtin_bswap16(uint16_t(s.lx));
    *GuestPtr<uint16_t>(state + 10) = __builtin_bswap16(uint16_t(s.ly));
    *GuestPtr<uint16_t>(state + 12) = __builtin_bswap16(uint16_t(s.rx));
    *GuestPtr<uint16_t>(state + 14) = __builtin_bswap16(uint16_t(s.ry));
    Return(ctx, X_ERROR_SUCCESS);
}

GUEST_EXPORT(XamInputSetState)
{
    // (user, flags, XINPUT_VIBRATION*): left and right motor speeds, big-endian.
    const uint32_t user = ctx.r3.u32;
    PadState s;
    if (!ReadPad(user, s, false))
    {
        Return(ctx, X_ERROR_DEVICE_NOT_CONNECTED);
        return;
    }
    // A pad's rumble goes to its XInput pad, or its SDL pad (a racing wheel's force feedback comes through the
    // XInputdFF calls, imports_ff.cpp).
    if (ctx.r5.u32)
    {
        const uint16_t low = __builtin_bswap16(*GuestPtr<uint16_t>(ctx.r5.u32)), high = __builtin_bswap16(*GuestPtr<uint16_t>(ctx.r5.u32 + 2));
        XINPUT_STATE x{};
        const uint32_t place = PadPlace(user);
        if (const int pad = XInputIndex(place); pad >= 0 && !PadSlotKnownEmpty(pad) && CachedXInputGetState(pad, &x) == ERROR_SUCCESS)
        {
            XINPUT_VIBRATION v{};
            v.wLeftMotorSpeed = low;
            v.wRightMotorSpeed = high;
            XInputSetState(DWORD(pad), &v);
        }
        else if (const int sdl = int(place) - XInputPadsConnected(); place < XUSER_MAX_COUNT && sdl >= 0)
            GamepadRumble(uint32_t(sdl), low, high);
    }
    Return(ctx, X_ERROR_SUCCESS);
}

// Content packages (saves) --------------------------------------------------------------

// XCONTENT_DATA's fileName (at +264, 42 bytes), cut at the first unprintable byte too (FM3-QUIRKS Q14: a name may be
// followed by garbage).
static std::string ContentFileName(uint32_t data)
{
    std::string name(GuestPtr<char>(data + 8 + 256), strnlen(GuestPtr<char>(data + 8 + 256), 42));
    for (size_t i = 0; i < name.size(); i++)
        if (name[i] < 0x20 || name[i] > 0x7E)
        {
            name.resize(i);
            break;
        }
    return name;
}

// XamContentCreateEx / XamContentCreate: mounts a content package's folder as <rootName>:. The two differ only
// in where the XOVERLAPPED is (Ex: 9th argument after cacheSize/contentSize; the older XamContentCreate, which
// PGR3's 2005 XAM library uses for its SAVE: device: r9).
static void ContentCreate(PPCContext& __restrict ctx, uint8_t* base, uint32_t overlapped);

GUEST_EXPORT(XamContentCreateEx)
{
    // (user, rootName, XCONTENT_DATA*, flags, disposition*, license*, cacheSize, contentSize (u64), overlapped)
    ContentCreate(ctx, base, StackArg(ctx, 8));
}

GUEST_EXPORT(XamContentCreate)
{
    // (user, rootName, XCONTENT_DATA*, flags, disposition*, license*, overlapped)
    ContentCreate(ctx, base, ctx.r9.u32);
}

static void ContentCreate(PPCContext& __restrict ctx, uint8_t* base, uint32_t overlapped)
{
    const std::string root = GuestString(ctx.r4.u32);
    const uint32_t data = ctx.r5.u32;
    // XCONTENT_DATA: deviceId, contentType, displayName[128] (wide), fileName[42].
    const std::string fileName = ContentFileName(data);
    const uint32_t contentType = LoadBE32(data + 4);
    std::filesystem::path dir = ContentTypeDir(contentType) / fileName;
    std::error_code ec;
    // A downloadable package installed in the shared folder: mounted read-only from there.
    const bool shared = contentType == 2 && std::filesystem::is_directory(DlcDir() / fileName, ec);
    if (shared)
        dir = DlcDir() / fileName;
    const bool existed = shared || std::filesystem::exists(dir, ec);
    const uint32_t flags = ctx.r6.u32;
    const uint32_t mode = flags & 0xF; // 1 create new, 2 create always, 3 open, 4 open always
    if (!existed && mode == 3)
    {
        FinishUi(ctx, overlapped, X_ERROR_FILE_NOT_FOUND);
        return;
    }
    if (!shared)
        std::filesystem::create_directories(dir, ec);
    if (!existed)
    {
        std::u16string title;
        for (uint32_t i = 0; i < 128; i++)
        {
            const uint16_t c = __builtin_bswap16(*GuestPtr<uint16_t>(data + 8 + i * 2));
            if (!c)
                break;
            title += char16_t(c);
        }
        std::ofstream(TitlePath(contentType, fileName), std::ios::binary).write(reinterpret_cast<const char*>(title.data()), title.size() * 2);
    }
    const std::string device = shared ? "\\Device\\Dlc\\" + fileName
                                      : "\\Device\\Content\\" + dir.parent_path().filename().string() + "\\" + fileName;
    VfsAddLink(root + ":", device);
    Log("content: %s: -> %s", root.c_str(), dir.string().c_str());
    StoreIfNonNull(ctx.r7.u32, existed ? 2 : 1); // XCONTENT_OPENED_EXISTING : XCONTENT_CREATED_NEW
    // The license mask of a downloadable package (<package>.license, from its header; see
    // tools/stfs.py install): titles skip content that is not licensed.
    uint32_t licenseMask = 0;
    if (shared)
        if (std::ifstream in(DlcDir() / (fileName + ".license")); in)
            in >> std::hex >> licenseMask;
    // PGR3_DLC_LICENSE_MASK=<hex> (e.g. FFFFFFFF, as hl360 grants): overrides the packages' own masks (Disc 2's are 0).
    if (const char* v = getenv("PGR3_DLC_LICENSE_MASK"); shared && v)
        licenseMask = uint32_t(strtoul(v, nullptr, 16));
    StoreIfNonNull(ctx.r8.u32, licenseMask);
    FinishUi(ctx, overlapped);
}

GUEST_EXPORT(XamContentClose)
{
    VfsRemoveLink(GuestString(ctx.r3.u32) + ":");
    FinishUi(ctx, ctx.r4.u32);
}

GUEST_EXPORT(XamContentOpenFile)
{
    // (user, rootName, packagePath, flags, disposition*, license*, overlapped): mounts a content package
    // file (STFS) as a root. FM4 mounts its Kinect data this way (Database.xmplr as "stexemplar",
    // NuiIdentity.bin.be as "nuiidentity", HeadPosition.xmplr as "headposition"). Mounting STFS packages
    // isn't supported yet, so the call fails and FM4 turns Kinect identity off, as it does on a
    // console whose Kinect content is missing.
    LOG_ONCE("XamContentOpenFile: STFS package mounts aren't supported (%s as %s)", GuestString(ctx.r5.u32).c_str(),
        GuestString(ctx.r4.u32).c_str());
    FinishUi(ctx, ctx.r9.u32, X_ERROR_FILE_NOT_FOUND);
}

GUEST_EXPORT(XamContentFlush) { FinishUi(ctx, ctx.r4.u32); }
GUEST_EXPORT(XamContentDelete)
{
    // (user, XCONTENT_DATA*, overlapped)
    const uint32_t data = ctx.r4.u32;
    const std::string fileName = ContentFileName(data);
    std::error_code ec;
    if (!fileName.empty())
    {
        const uint32_t type = LoadBE32(data + 4);
        std::filesystem::remove_all(ContentTypeDir(type) / fileName, ec);
        std::filesystem::remove(TitlePath(type, fileName), ec);
        Log("content: deleted %08X/%s", type, fileName.c_str());
    }
    FinishUi(ctx, ctx.r5.u32);
}

GUEST_EXPORT(XamContentGetCreator)
{
    // (user, data*, isCreator*, xuid*, overlapped)
    StoreIfNonNull(ctx.r5.u32, 1);
    if (ctx.r6.u32)
        StoreBE64(ctx.r6.u32, Xuid());
    FinishUi(ctx, ctx.r7.u32);
}

GUEST_EXPORT(XamContentGetDeviceState)
{
    FinishUi(ctx, ctx.r4.u32);
}

GUEST_EXPORT(XamContentGetDeviceData)
{
    // (deviceId, XDEVICE_DATA*)
    const uint32_t data = ctx.r4.u32;
    memset(GuestPtr(data), 0, 0x50);
    StoreBE32(data + 0, ctx.r3.u32);
    StoreBE32(data + 4, 1);                 // device type: HDD
    StoreBE64(data + 8, 20ull << 30);        // total bytes
    StoreBE64(data + 16, 16ull << 30);       // free bytes
    Return(ctx, X_ERROR_SUCCESS);
}

namespace
{
// DLC database patches (session 18; OPEN-ISSUES C1). Each car pack's zip (Media\DLCZips\<name>.zip) holds
// media/db/patch/*.sql / *_merge.slt, the rows its cars need in the game database. The game looks for them as
// loose files in a folder named after the zip (DLCRoot<n>:\media\dlczips\<name>\media\db\patch\<file>, checked
// with PGR3_TRACE_FILES: "attributes not found" for every one), which the packages don't have, so no DLC patch
// ever ran. The FM2 port found the same (its eda8833) and unpacks them; so do we, once per zip (a stamp file
// with the zip's size and time). PGR3_NO_DLC_PATCHES=1 removes what we unpacked again (A/B for crash C1).
void UnpackDlcPatches(const std::filesystem::path& package)
{
    static const bool off = getenv("PGR3_NO_DLC_PATCHES") != nullptr;
    std::error_code ec;
    for (const auto& z : std::filesystem::directory_iterator(package / "Media" / "DLCZips", ec))
    {
        if (!z.is_regular_file(ec) || _stricmp(z.path().extension().string().c_str(), ".zip") != 0)
            continue;
        const std::filesystem::path folder = z.path().parent_path() / z.path().stem();
        const std::filesystem::path stamp = folder / ".fm3-db-patches";
        if (off)
        {
            std::ifstream in(stamp);
            std::string line;
            std::getline(in, line); // (the zip's size and time)
            int removed = 0;
            while (std::getline(in, line))
                removed += std::filesystem::remove(folder / std::filesystem::path(line).make_preferred(), ec) ? 1 : 0;
            in.close();
            if (std::filesystem::remove(stamp, ec))
                Log("content: %s: %d database patch file(s) removed (PGR3_NO_DLC_PATCHES)", z.path().filename().string().c_str(), removed);
            continue;
        }
        const std::string want =
            std::to_string(z.file_size(ec)) + " " + std::to_string(z.last_write_time(ec).time_since_epoch().count());
        {
            std::ifstream in(stamp);
            std::string have;
            std::getline(in, have);
            if (have == want)
                continue;
        }
        std::vector<std::string> written;
        ForEachZipMemberInFile(z.path(), "media/db/patch/", [&](const std::string& name, const std::vector<uint8_t>& data) {
            std::string lower = name;
            for (char& c : lower)
                c = char(tolower(uint8_t(c)));
            if (lower.rfind("media/db/patch/", 0) != 0 || lower.back() == '/' || lower.find("..") != std::string::npos)
                return;
            const std::filesystem::path out = folder / std::filesystem::path(name).make_preferred();
            std::filesystem::create_directories(out.parent_path(), ec);
            std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
            written.push_back(name);
            Log("content: %s: database patch %s (%zu bytes) unpacked", z.path().filename().string().c_str(), name.c_str(), data.size());
        });
        if (written.empty())
            continue;
        std::ofstream s(stamp);
        s << want << "\n";
        for (const std::string& name : written)
            s << name << "\n";
    }
}
}

GUEST_EXPORT(XamContentCreateEnumerator)
{
    // (user, deviceId, contentType, flags, itemCount, bufferSize*, handle*): lists the
    // profile's packages of that type (all types for 0).
    auto e = std::make_shared<EnumeratorObject>();
    const uint32_t wanted = ctx.r5.u32;
    std::error_code ec;
    for (const auto& typeDir : std::filesystem::directory_iterator(ContentDir(), ec))
    {
        uint32_t type = 0;
        if (!typeDir.is_directory() || sscanf(typeDir.path().filename().string().c_str(), "%x", &type) != 1 || (wanted && type != wanted))
            continue;
        for (const auto& package : std::filesystem::directory_iterator(typeDir.path(), ec))
        {
            const std::string fileName = package.path().filename().string();
            if (!package.is_directory() || fileName.size() > 42)
                continue;
            ContentItem item{ type, {}, fileName };
            std::ifstream in(TitlePath(type, fileName), std::ios::binary);
            std::string bytes((std::istreambuf_iterator<char>(in)), {});
            item.displayName.assign(reinterpret_cast<const char16_t*>(bytes.data()), bytes.size() / 2);
            if (item.displayName.empty())
                item.displayName.assign(fileName.begin(), fileName.end());
            e->items.push_back(std::move(item));
        }
    }
    // Downloadable content is shared by all profiles: <user dir>\dlc\<package>.
    if (!wanted || wanted == 2)
        for (const auto& package : std::filesystem::directory_iterator(DlcDir(), ec))
        {
            const std::string fileName = package.path().filename().string();
            // Only finished installs: the installer (launcher Disc2.cs/Stfs.cs) writes <package>.license last.
            if (!package.is_directory() || fileName.size() > 42 || !std::filesystem::exists(DlcDir() / (fileName + ".license"), ec))
                continue;
            UnpackDlcPatches(package.path());
            ContentItem item{ 2, {}, fileName };
            std::ifstream in(DlcDir() / (fileName + ".title"), std::ios::binary);
            std::string bytes((std::istreambuf_iterator<char>(in)), {});
            item.displayName.assign(reinterpret_cast<const char16_t*>(bytes.data()), bytes.size() / 2);
            if (item.displayName.empty())
                item.displayName.assign(fileName.begin(), fileName.end());
            e->items.push_back(std::move(item));
        }
    Log("content: enumerating %zu packages of type %08X", e->items.size(), wanted);
    StoreIfNonNull(ctx.r8.u32, std::max(ctx.r7.u32, 1u) * kContentDataSize);
    StoreIfNonNull(ctx.r9.u32, CreateHandle(e));
    Return(ctx, X_ERROR_SUCCESS);
}

GUEST_EXPORT(XamCreateEnumeratorHandle)
{
    StoreIfNonNull(StackArg(ctx, 8), CreateHandle(std::make_shared<EnumeratorObject>()));
    Return(ctx, X_ERROR_SUCCESS);
}

GUEST_EXPORT(XamEnumerate)
{
    // (handle, flags, buffer, size, itemsReturned*, overlapped)
    auto e = std::dynamic_pointer_cast<EnumeratorObject>(GetHandle(ctx.r3.u32));
    uint32_t count = 0;
    if (e)
    {
        const uint32_t buffer = ctx.r5.u32, capacity = ctx.r6.u32 / kContentDataSize;
        for (; count < capacity && e->next < e->items.size(); count++, e->next++)
        {
            const ContentItem& item = e->items[e->next];
            const uint32_t d = buffer + count * kContentDataSize;
            memset(GuestPtr(d), 0, kContentDataSize);
            StoreBE32(d + 0, 1); // the hard drive
            StoreBE32(d + 4, item.type);
            for (size_t i = 0; i < item.displayName.size() && i < 127; i++)
                *GuestPtr<uint16_t>(d + 8 + uint32_t(i) * 2) = __builtin_bswap16(uint16_t(item.displayName[i]));
            memcpy(GuestPtr(d + 8 + 256), item.fileName.data(), item.fileName.size());
        }
    }
    StoreIfNonNull(ctx.r7.u32, count);
    FinishUi(ctx, ctx.r8.u32, count ? X_ERROR_SUCCESS : X_ERROR_NO_MORE_FILES);
}

// Tasks ----------------------------------------------------------------------------

GUEST_EXPORT(XamTaskSchedule)
{
    // (callback, message, unknown, handle*)
    auto t = CreateGuestThread(ctx.r3.u32, ctx.r4.u32, 0, 0x10000, false, "xam task");
    StoreIfNonNull(ctx.r6.u32, t->handle);
    Return(ctx, X_STATUS_SUCCESS);
}

GUEST_EXPORT(XamTaskShouldExit) { Return(ctx, 0); }
GUEST_EXPORT(XamTaskCloseHandle) { CloseHandle(ctx.r3.u32); Return(ctx, X_STATUS_SUCCESS); }

// Live, sessions, voice: offline ------------------------------------------------------

// XMsg to system apps. 0xFA is XMP, the music player: report it idle
// (no custom soundtrack) at full volume. Arguments arrive as a struct of
// big-endian dwords at r5.
uint32_t XmpMessage(uint32_t message, uint32_t args, uint32_t length); // audio/xmp.cpp

GUEST_EXPORT(XMsgInProcessCall)
{
    const uint32_t app = ctx.r3.u32, message = ctx.r4.u32, args = ctx.r5.u32;
    if (app == 0xFC)
    {
        // XLiveBase: the title's profile manager starts with a request here (00058004) and
        // gives up if it fails: no sign-in tracking, so "No Gamer Profiles" and no saves.
        LOG_ONCE("XLiveBase message %08X answered with success", message);
        Return(ctx, 0);
        return;
    }
    if (app != 0xFA)
    {
        LOG_ONCE("XMsgInProcessCall to app %X (message %08X) not supported", app, message);
        Return(ctx, 0x80004005); // E_FAIL
        return;
    }
    // The media player (src/audio/xmp.cpp): the title's music playlists, decoded and handed to its capture callback.
    // PGR3_NO_XMP=1: the old answers below (status idle, success for the rest: no music).
    if (static const bool noXmp = getenv("PGR3_NO_XMP") != nullptr; !noXmp)
    {
        Return(ctx, XmpMessage(message, args, ctx.r6.u32));
        return;
    }
    switch (message)
    {
    case 0x00070009: // get status (client, status*)
        StoreIfNonNull(LoadBE32(args + 4), 0);
        break;
    case 0x0007000B: // get volume (client, float*)
    {
        const float one = 1.0f;
        uint32_t bits;
        memcpy(&bits, &one, 4);
        StoreIfNonNull(LoadBE32(args + 4), bits);
        break;
    }
    case 0x0007001B: // XMPGetPlaybackController (client, controller*, locked*)
        // The title controls playback and the user hasn't taken it over. Leaving `locked` unwritten
        // handed the title stack garbage: read as the user's own soundtrack playing, the title faded
        // its music out (Top Spin 4's port found it; FM4's menu music cut in and out).
        StoreIfNonNull(LoadBE32(args + 4), 0);
        StoreIfNonNull(LoadBE32(args + 8), 0);
        break;
    default:
        LOG_ONCE("XMP message %08X answered with success", message);
        break;
    }
    Return(ctx, 0);
}
// (app, message, overlapped, buffer, length): the media player's requests (app 0xFA) go to src/audio/xmp.cpp, as the
// in-process ones do, completed at once (PGR3 sends its playlist and play requests this way); everything else fails.
void StartIoRequest(PPCContext& ctx)
{
    static const bool noXmp = getenv("PGR3_NO_XMP") != nullptr;
    if (ctx.r3.u32 == 0xFA && !noXmp)
    {
        const uint32_t result = XmpMessage(ctx.r4.u32, ctx.r6.u32, ctx.r7.u32);
        FinishUi(ctx, ctx.r5.u32, result == 0 ? X_ERROR_SUCCESS : X_ERROR_FUNCTION_FAILED);
        return;
    }
    FinishUi(ctx, ctx.r5.u32, X_ERROR_FUNCTION_FAILED);
}
GUEST_EXPORT(XMsgStartIORequest) { StartIoRequest(ctx); }
// (app, message, buffer, length): as XMsgInProcessCall. PGR3 sends media player requests this way too (it was an
// unimplemented import: lr 82459924, right after the game made its playlists).
GUEST_EXPORT(XMsgSystemProcessCall)
{
    static const bool noXmp = getenv("PGR3_NO_XMP") != nullptr;
    if (ctx.r3.u32 == 0xFA && !noXmp)
    {
        Return(ctx, XmpMessage(ctx.r4.u32, ctx.r5.u32, ctx.r6.u32));
        return;
    }
    LOG_ONCE("XMsgSystemProcessCall to app %X (message %08X) not supported", ctx.r3.u32, ctx.r4.u32);
    Return(ctx, 0x80004005);
}
GUEST_EXPORT(XMsgStartIORequestEx) { StartIoRequest(ctx); }
GUEST_EXPORT(XMsgCancelIORequest) { Return(ctx, X_ERROR_SUCCESS); }
GUEST_EXPORT(XamSessionCreateHandle) { StoreIfNonNull(ctx.r3.u32, CreateHandle(std::make_shared<EnumeratorObject>())); Return(ctx, X_ERROR_SUCCESS); }
GUEST_EXPORT(XamSessionRefObjByHandle) { StoreIfNonNull(ctx.r4.u32, 0); Return(ctx, X_ERROR_FUNCTION_FAILED); }
GUEST_EXPORT(XamVoiceCreate) { Return(ctx, X_ERROR_DEVICE_NOT_CONNECTED); }
GUEST_EXPORT(XamVoiceClose) { Return(ctx, 0); }
GUEST_EXPORT(XamVoiceHeadsetPresent) { Return(ctx, 0); }
GUEST_EXPORT(XamVoiceSubmitPacket) { Return(ctx, X_ERROR_DEVICE_NOT_CONNECTED); }

// Keys and signing: report every signature as valid ---------------------------------------

GUEST_EXPORT(XeKeysConsolePrivateKeySign)
{
    memset(GuestPtr(ctx.r4.u32), 0, 0x228);
    Return(ctx, 1);
}

GUEST_EXPORT(XeKeysConsoleSignatureVerification)
{
    StoreIfNonNull(ctx.r5.u32, 0);
    Return(ctx, 1);
}

// Network: no link. Every call fails cleanly ------------------------------------------

GUEST_EXPORT(NetDll_XNetStartup) { Return(ctx, 0); }
GUEST_EXPORT(NetDll_XNetCleanup) { Return(ctx, 0); }
GUEST_EXPORT(NetDll_WSAStartup) { Return(ctx, 0); }
GUEST_EXPORT(NetDll_WSACleanup) { Return(ctx, 0); }
GUEST_EXPORT(NetDll_WSAGetLastError) { Return(ctx, 10050); } // WSAENETDOWN
GUEST_EXPORT(NetDll_XNetGetEthernetLinkStatus) { Return(ctx, 0); }
GUEST_EXPORT(NetDll_XNetGetTitleXnAddr) { Return(ctx, 1); } // XNET_GET_XNADDR_NONE
GUEST_EXPORT(NetDll_XNetGetConnectStatus) { Return(ctx, 3); } // lost
GUEST_EXPORT(NetDll_socket) { Return(ctx, 0xFFFFFFFF); }
GUEST_EXPORT(NetDll_closesocket) { Return(ctx, 0); }
GUEST_EXPORT(NetDll_XNetRandom)
{
    // (caller, buffer, length)
    for (uint32_t i = 0; i < ctx.r5.u32; i++)
        GuestPtr<uint8_t>(ctx.r4.u32)[i] = uint8_t(rand());
    Return(ctx, 0);
}
