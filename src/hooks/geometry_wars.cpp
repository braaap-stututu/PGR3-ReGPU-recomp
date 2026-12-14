// Geometry Wars 1 and 2 (the garage's arcade cabinets) are a program of their own on the disc, gw.xex, which this port
// doesn't recompile. The UI's Lua function for them (sub_823750B8: which game as its argument, no results) sets the launch
// data and starts GAME:\gw.xex, which ended in XamLoaderLaunchTitle closing the game without a word (GitHub issue 4).
// Now it says so and goes back to the UI: no results, as the function itself returns when its argument is no number.
#include "kernel/imports.h"
#include "log.h"
#include "quit_prompt.h"

PPC_FUNC(sub_823750B8)
{
    Log("geometry wars: not part of this port, staying in the game");
    ShowNotice(L"Geometry Wars isn't available", L"It's a separate program this port doesn't include.");
    ctx.r3.s64 = 0;
}
