using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

namespace PGR3Launcher;

/// <summary>Where things are: the install (pgr3.exe, game\disc) and the user folder.</summary>
public static class Paths
{
    // The renderer is built in: each ReGPU is its own pgr3.exe with its own DLLs beside it (dxcompiler differs), so each
    // lives in its own folder. Vulkan (ReGPU-V, thirdparty/ReGPU-vk) is the main build; Direct3D 12 (thirdparty/ReGPU + the
    // patch stack) the alternative. First existing path wins: an install, a Windows checkout, the Deck's cross-builds.
    static readonly string[][] VulkanExes = [["pgr3.exe"], ["build", "rel", "pgr3.exe"], ["build", "deckvk", "pgr3.exe"]];
    static readonly string[][] D3D12Exes = [["d3d12", "pgr3.exe"], ["build", "rel-d3d12", "pgr3.exe"], ["build", "deck", "pgr3.exe"]];
    // (Above Root: static fields start in this order, and FindRoot reads these.)
    /// <summary>The install folder: PGR3_ROOT, else the first folder up from the launcher that holds a pgr3.exe build
    /// (a source checkout) or pgr3.exe itself (an install).</summary>
    public static readonly string Root = Env("PGR3_ROOT") ?? FindRoot();

    public static string ExeFor(string renderer)
    {
        var list = renderer == "d3d12" ? D3D12Exes : VulkanExes;
        var paths = list.Select(p => Under(Root, p)).ToList();
        return paths.FirstOrDefault(File.Exists) ?? paths[1];
    }
    /// <summary>PGR3_EXE, else the build of the renderer chosen in the launcher.</summary>
    public static string Exe => Env("PGR3_EXE") ?? ExeFor(GameSettings.Load().Renderer);
    public static IEnumerable<string> AllExes
    {
        get
        {
            if (Env("PGR3_EXE") is { } e) yield return e;
            foreach (var p in VulkanExes.Concat(D3D12Exes)) yield return Under(Root, p);
        }
    }
    static string Under(string root, string[] parts) => Path.Combine(new[] { root }.Concat(parts).ToArray());
    /// <summary>The extracted Europe disc: game\disc in a source checkout (play.cmd's), else game\.</summary>
    public static string GameDirDefault => Directory.Exists(Path.Combine(Root, "game", "disc")) ? Path.Combine(Root, "game", "disc") : Path.Combine(Root, "game");
    /// <summary>PGR3_GAME_DIR, else the folder chosen in the launcher, else the default.</summary>
    public static string GameDir => Env("PGR3_GAME_DIR") ?? (GameSettings.Load().GameFolder is { Length: > 0 } g ? g : GameDirDefault);
    public static bool GameDirFromEnv => Env("PGR3_GAME_DIR") is not null;
    /// <summary>The portable release (tools\package.ps1): a portable.txt beside pgr3.exe keeps everything in the
    /// install folder: saves, settings and caches in user\, the log in user\run, the launcher's web view data in
    /// user\webview. pgr3.exe makes the same choice by itself (src/user_dir.cpp).</summary>
    public static readonly bool Portable = File.Exists(Path.Combine(Root, "portable.txt"));
    /// <summary>PGR3_USER_DIR (launcher.cmd sets out\user, as play.cmd does), else the install's user\ when portable,
    /// else Documents\pgr3 as pgr3.exe picks it (src/user_dir.cpp).</summary>
    public static readonly string User = Env("PGR3_USER_DIR") is { } u ? Path.GetFullPath(u)
        : Portable ? Path.Combine(Root, "user")
        : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "pgr3");
    public static string SettingsFile => Path.Combine(User, "settings.ini");
    /// <summary>Where pgr3.exe runs, so pgr3.log and the debug server's out\ folders land where play.cmd puts them
    /// (portable: user\run).</summary>
    public static string RunDir => Portable ? Path.Combine(User, "run") : Path.Combine(Root, "out", "run");
    /// <summary>WebView2's data (cache, local storage): the user folder when portable, else the temp folder.</summary>
    public static string WebViewData => Portable ? Path.Combine(User, "webview") : Path.Combine(Path.GetTempPath(), "PGR3Launcher-webview");
    public static string Log => Path.Combine(RunDir, "pgr3.log");

    static string? Env(string name) => Environment.GetEnvironmentVariable(name) is { Length: > 0 } v ? v : null;

    static string FindRoot()
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
            if (VulkanExes.Concat(D3D12Exes).Any(p => File.Exists(Under(dir.FullName, p))))
                return dir.FullName;
        return Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, ".."));
    }
}

/// <summary>
/// settings.ini in the user folder, the file pgr3.exe reads (src/settings.cpp). Keys the launcher doesn't know are kept
/// as they are.
/// </summary>
public sealed class GameSettings
{
    public string Profile { get; set; } = "Player";
    public string Resolution { get; set; } = "1280x720";
    public string Aspect { get; set; } = "auto";
    public bool Fullscreen { get; set; }
    public bool Vsync { get; set; } = true;
    public int MaxFps { get; set; } = 60;
    public int Msaa { get; set; } = 1;
    public string Aa { get; set; } = "off";
    public string Ssaa { get; set; } = "1";
    public bool Eqaa { get; set; }
    public string Renderer { get; set; } = "vulkan";   // renderer: vulkan (main) | d3d12; launcher only, picks the pgr3.exe build (Paths.Exe)
    public static readonly string[] Renderers = ["vulkan", "d3d12"];
    public string Gpu { get; set; } = "";             // gpu: the graphics card by name (ReGPU's REGPU_ADAPTER); "" = Windows' choice
    public int Monitor { get; set; }                   // monitor: the display's Windows number (\\.\DISPLAY<n>, REGPU_MONITOR); 0 = the main one
    public int Brightness { get; set; } = 100;         // brightness: percent, 100 = the game's own (REGPU_BRIGHTNESS); Vulkan only
    public string Upscaler { get; set; } = "off";
    public int Upscale { get; set; } = 1;              // upscale_quality: 0 native .. 4 ultra performance
    public int Sharpening { get; set; } = 50;          // percent; settings.ini holds 0-1
    public int Language { get; set; } = 1;
    public string PerfPreset { get; set; } = "off";    // perf_preset: ReGPU's Hyper presets (src/gpu_host.cpp)
    public static readonly string[] PerfPresets = ["off", "mild", "low", "extreme", "potato", "auto"];
    public bool FpsPanel { get; set; }                 // fps_panel: fps counter and frame-time graph (read by the game)
    public bool PerfLogLight { get; set; }             // perf_log_light: REGPU_PERF_LITE, one line a second in pgr3.log
    public bool AnisoFromGame { get; set; }            // aniso_from_game: each texture's own anisotropy instead of 16x
    public bool DxcShaders { get; set; }               // shader_compiler=dxc
    public bool VramUploadRing { get; set; }           // vram_upload_ring: ReGPU's upload ring always in VRAM; off = chosen by measuring (session 5)
    public bool AsyncPresent { get; set; } = true;     // async_present
    // Launcher only, set on the game's environment at launch (Game.Launch):
    public bool Anisotropy { get; set; } = true;       // off: REGPU_NO_ANISO
    public bool HideShaderOverlay { get; set; }        // REGPU_NO_OVERLAY
    public bool Timer { get; set; } = true;            // the test timer (off: PGR3_NO_TIMER)
    public bool PerfLog { get; set; }                  // REGPU_PERF: frame timings in pgr3.log (costs the draw thread)
    public bool DrawWorkers { get; set; }              // PGR3_DRAW_THREAD_PIECES (slower here: session 4)
    public bool DebugServer { get; set; } = true;      // REGPU_DEBUG on port 7342 (tools\pgr3ctl.ps1)
    public bool QuitBox { get; set; } = true;          // quit_box; off: PGR3_NO_QUIT_PROMPT (src/quit_prompt.cpp: F4, or BACK + START held)
    public bool PinThreads { get; set; }               // pin_threads: PGR3_PIN=auto (src/kernel/thread.cpp; slower on the Deck, session 10)
    public string GameFolder { get; set; } = "";       // launcher only: empty = Paths.GameDirDefault

    // The VR tab (session 7's head tracking; the FM3 launcher's scheme): the headset mode its Play button starts
    // (PGR3_VR for that run) and that run's resolution ("same" = the Graphics tab's), kept as vr_mode / vr_resolution.
    // settings.ini's vr itself stays off, so a start without the VR tab (Play, play.cmd) is a normal one.
    public string VrMode { get; set; } = "cockpit";
    public string VrResolution { get; set; } = "same";
    // vr_pace: the frame cap follows the headset's display rate in the head-tracked modes (read by the game; on by default).
    public bool VrPace { get; set; } = true;

    // The Triple screens tab. Like VR, triple screen is on only for runs started there (PGR3_TRIPLE, PGR3_RESOLUTION and
    // PGR3_FULLSCREEN for that run; settings.ini's triple stays 0): its resolution ("same" = the Graphics tab's; normally
    // the three screens together) and fullscreen. The layout is read by the game (triple_* keys, src/gpu_host.cpp ->
    // src/hooks/triple_screen.cpp): triple_mode auto (triple_fov: each screen's vertical field of view in degrees, "0" =
    // the camera's own) or physical (screen diagonal in inches, eye distance in cm, bezel and gap in mm, each side
    // screen's angle from the centre screen's plane in degrees, 0 = facing the eye).
    public string TripleResolution { get; set; } = "same";
    public bool TripleFullscreen { get; set; } = true;
    public string TripleFov { get; set; } = "0";
    public string TripleMode { get; set; } = "auto";
    public double TripleDiag { get; set; } = 27;
    public double TripleDist { get; set; } = 60;
    public double TripleBezelMm { get; set; }
    public double TripleGapMm { get; set; }
    public double TripleAngleLeft { get; set; }
    public double TripleAngleRight { get; set; }

    // Telemetry (session 7, src/hooks/telemetry.cpp): Forza "Data Out" packets over UDP. settings.ini telemetry=<ip>:<port>
    // while on and "off" otherwise; the address is kept in telemetry_target (launcher only) so switching it off keeps it.
    public bool Telemetry { get; set; }
    public string TelemetryTarget { get; set; } = DefaultTelemetryTarget;
    public string TelemetryFormat { get; set; } = "fm7"; // telemetry_format: fm7 (311 bytes) | fh (Forza Horizon 4/5, 324 bytes)
    public int TelemetryHz { get; set; } = 60;            // telemetry_hz: packets a second at most; 0 = every world update
    public const string DefaultTelemetryTarget = "127.0.0.1:5300";
    // Racing wheel (the Controls tab, BindingsHost.cs; the game's src/input/wheel.cpp and physics/ffb_settings.cpp): force
    // feedback strength, the spring and damper on top of it (percent), the steering force reversed, the wheel's
    // rotation (0: its own); the force feedback mode and each effect's strength (percent of its default, re-read by the
    // game within a second while it runs), FfbKeys in the order the Controls tab shows them. The Controls tab owns
    // these: the main page's saves keep the file's (Bridge.SaveFromPage).
    public int WheelStrength { get; set; } = 50;
    public int WheelSpring { get; set; } = 50;
    public bool WheelReverse { get; set; }
    public int WheelRotation { get; set; }
    public bool FfbPhysics { get; set; } = true; // ffb_model: from the handling (the default) or the game's own
    public bool SteerAnim { get; set; }
    public bool SteerLinear { get; set; }
    public bool ShifterClutch { get; set; } // shifter_clutch: the H-shifter's gears go in only with the clutch pressed
    public static readonly string[] FfbKeys = ["align", "oversteer", "follow", "bike", "bumpstop", "scrub", "texture", "impact", "damping", "spring", "engine", "limiter", "shift", "rumble"];
    public int CarRotation { get; set; }
    public int BikeRotation { get; set; }
    public Dictionary<string, int> Ffb { get; set; } = FfbKeys.ToDictionary(k => k, k => k == "rumble" ? 0 : 100);

    static readonly string[] Known = ["profile", "renderer", "gpu", "monitor", "brightness", "resolution", "aspect", "fullscreen", "vsync", "max_fps", "msaa", "aa", "ssaa", "eqaa",
        "upscaler", "upscale_quality", "sharpness", "language", "perf_preset", "fps_panel", "perf_log_light", "aniso_from_game",
        "shader_compiler", "vram_upload_ring", "async_present", "anisotropy", "hide_shader_overlay", "timer", "perf_log", "draw_workers",
        "debug_server", "quit_box", "pin_threads", "game_folder",
        "vr", "vr_mode", "vr_resolution", "vr_pace",
        "triple", "triple_resolution", "triple_fullscreen", "triple_fov", "triple_mode", "triple_diag", "triple_dist", "triple_bezel_mm",
        "triple_gap_mm", "triple_angle_left", "triple_angle_right",
        "telemetry", "telemetry_target", "telemetry_format", "telemetry_hz",
        "wheel_strength", "wheel_spring", "wheel_reverse", "wheel_rotation", "ffb_mode", "ffb_model", "steer_anim", "steer_linear", "shifter_clutch", "car_rotation",
        "bike_rotation", .. FfbKeys.Select(k => "ffb_" + k)];

    public static GameSettings Load()
    {
        var s = new GameSettings();
        foreach (var (k, v) in Read())
            switch (k)
            {
                case "profile": s.Profile = v; break;
                case "resolution": s.Resolution = v; break;
                case "aspect": s.Aspect = v; break;
                case "fullscreen": s.Fullscreen = v == "1"; break;
                case "vsync": s.Vsync = v == "1"; break;
                case "max_fps": s.MaxFps = int.TryParse(v, out var f) ? f : 60; break;
                case "msaa": s.Msaa = int.TryParse(v, out var m) ? m : 1; break;
                case "aa": s.Aa = Options.Aa.Any(x => x.Value == v) ? v : "off"; break;
                case "ssaa": s.Ssaa = Options.Ssaa.Any(x => x.Value == v) ? v : "1"; break;
                case "eqaa": s.Eqaa = v == "1"; break;
                case "gpu": s.Gpu = v; break;
                case "monitor": s.Monitor = int.TryParse(v, out var mon) && mon > 0 ? mon : 0; break;
                case "brightness": s.Brightness = int.TryParse(v, out var bright) ? Math.Clamp(bright, 50, 200) : 100; break;
                case "renderer": s.Renderer = Renderers.Contains(v) ? v : "vulkan"; break;
                case "upscaler": s.Upscaler = Options.Upscalers.Any(u => u.Value == v) ? v : "off"; break;
                case "upscale_quality": s.Upscale = int.TryParse(v, out var q) ? Math.Clamp(q, 0, 4) : 1; break;
                case "sharpness":
                    s.Sharpening = double.TryParse(v, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var sh)
                        ? (int)Math.Round(sh * 100) : 50;
                    break;
                case "language": s.Language = int.TryParse(v, out var l) && l > 0 ? l : 1; break;
                case "perf_preset": s.PerfPreset = PerfPresets.Contains(v) ? v : "off"; break;
                case "fps_panel": s.FpsPanel = v == "1"; break;
                case "perf_log_light": s.PerfLogLight = v == "1"; break;
                case "aniso_from_game": s.AnisoFromGame = v == "1"; break;
                case "shader_compiler": s.DxcShaders = v == "dxc"; break;
                case "vram_upload_ring": s.VramUploadRing = v == "1"; break;
                case "async_present": s.AsyncPresent = v != "0"; break;
                case "anisotropy": s.Anisotropy = v != "0"; break;
                case "hide_shader_overlay": s.HideShaderOverlay = v == "1"; break;
                case "timer": s.Timer = v != "0"; break;
                case "perf_log": s.PerfLog = v == "1"; break;
                case "draw_workers": s.DrawWorkers = v == "1"; break;
                case "debug_server": s.DebugServer = v != "0"; break;
                case "quit_box": s.QuitBox = v != "0"; break;
                case "pin_threads": s.PinThreads = v == "1"; break;
                case "game_folder": s.GameFolder = v; break;
                // (A hand-written vr=<mode> from before the launcher had the tab: taken as the tab's mode.)
                case "vr": if (Options.VrModes.Any(x => x.Value == v)) s.VrMode = v; break;
                case "vr_mode": s.VrMode = Options.VrModes.Any(x => x.Value == v) ? v : "cockpit"; break;
                case "vr_resolution": s.VrResolution = RunResolution(v); break;
                case "vr_pace": s.VrPace = v != "0"; break;
                case "triple_resolution": s.TripleResolution = RunResolution(v); break;
                case "triple_fullscreen": s.TripleFullscreen = v != "0"; break;
                case "triple_fov": s.TripleFov = Options.TripleFov.Any(x => x.Value == v) ? v : "0"; break;
                case "triple_mode": s.TripleMode = v == "physical" ? "physical" : "auto"; break;
                case "triple_diag": s.TripleDiag = Num(v, 27, 10, 100); break;
                case "triple_dist": s.TripleDist = Num(v, 60, 20, 300); break;
                case "triple_bezel_mm": s.TripleBezelMm = Num(v, 0, 0, 100); break;
                case "triple_gap_mm": s.TripleGapMm = Num(v, 0, 0, 300); break;
                case "triple_angle_left": s.TripleAngleLeft = Num(v, 0, 0, 89); break;
                case "triple_angle_right": s.TripleAngleRight = Num(v, 0, 0, 89); break;
                case "telemetry_target": if (!s.Telemetry) s.TelemetryTarget = Target(v); break;
                case "telemetry":
                    s.Telemetry = v is not ("" or "0" or "off");
                    if (s.Telemetry) s.TelemetryTarget = Target(v);
                    break;
                case "telemetry_format": s.TelemetryFormat = v is "fh" or "fh4" or "fh5" ? "fh" : "fm7"; break;
                case "telemetry_hz": s.TelemetryHz = int.TryParse(v, out var hz) && Options.TelemetryRates.Any(x => x.Value == hz) ? hz : 60; break;
                case "wheel_strength": s.WheelStrength = int.TryParse(v, out var ws) ? Math.Clamp(ws, 0, 100) : 50; break;
                case "wheel_spring": s.WheelSpring = int.TryParse(v, out var wp) ? Math.Clamp(wp, 0, 100) : 50; break;
                case "wheel_reverse": s.WheelReverse = v == "1"; break;
                case "wheel_rotation": s.WheelRotation = int.TryParse(v, out var wr) ? Math.Clamp(wr, 0, 3600) : 0; break;
                // ffb_model; the older ffb_mode is dropped (every save wrote ffb_mode=game while that was the default).
                case "ffb_model": s.FfbPhysics = v != "game"; break;
                case "steer_anim": s.SteerAnim = v == "1"; break;
                case "steer_linear": s.SteerLinear = v == "1"; break;
                case "shifter_clutch": s.ShifterClutch = v == "1"; break;
                case "car_rotation": s.CarRotation = int.TryParse(v, out var cr) ? Math.Clamp(cr, 0, 3600) : 0; break;
                case "bike_rotation": s.BikeRotation = int.TryParse(v, out var br) ? Math.Clamp(br, 0, 3600) : 0; break;
                case var key when key.StartsWith("ffb_") && s.Ffb.ContainsKey(key[4..]):
                    if (int.TryParse(v, out var fg)) s.Ffb[key[4..]] = Math.Clamp(fg, 0, 200);
                    break;
            }
        return s;
    }

    static double Num(string v, double fallback, double min, double max) =>
        double.TryParse(v, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var d) ? Math.Clamp(d, min, max) : fallback;

    /// <summary>A VR or triple-screen run's resolution: "same" (the Graphics tab's) or WIDTHxHEIGHT.</summary>
    static string RunResolution(string v) => System.Text.RegularExpressions.Regex.IsMatch(v, @"^\d{3,5}x\d{3,5}$") ? v : "same";

    /// <summary>The telemetry address as the game reads it: an IPv4 address, a port, or both ("127.0.0.1:5300").</summary>
    static string Target(string v)
    {
        var t = new string(v.Where(c => char.IsAsciiDigit(c) || c is '.' or ':').Take(21).ToArray());
        return t.Length > 0 ? t : DefaultTelemetryTarget;
    }

    public void Save()
    {
        var keep = Read().Where(kv => !Known.Contains(kv.Key)).ToList();
        var profile = new string(Profile.Trim().Where(c => !char.IsControl(c) && c != '=').Take(15).ToArray());
        var sharp = (Math.Clamp(Sharpening, 0, 100) / 100.0).ToString(System.Globalization.CultureInfo.InvariantCulture);
        var sb = new StringBuilder("# Project Gotham Racing 3 (pgr3) settings; the launcher edits this file.\n");
        sb.Append($"profile={(profile.Length > 0 ? profile : "Player")}\n");
        sb.Append($"resolution={Resolution}\naspect={Aspect}\nfullscreen={B(Fullscreen)}\nvsync={B(Vsync)}\nmax_fps={Math.Clamp(MaxFps, 30, 360)}\n");
        sb.Append($"msaa={(Options.Msaa.Any(x => x.Value == Msaa) ? Msaa : 1)}\n");
        sb.Append("aa=" + (Options.Aa.Any(x => x.Value == Aa) ? Aa : "off") + "\nssaa=" + (Options.Ssaa.Any(x => x.Value == Ssaa) ? Ssaa : "1") + "\neqaa=" + B(Eqaa) + "\n");
        sb.Append($"renderer={(Renderers.Contains(Renderer) ? Renderer : "vulkan")}\n");
        sb.Append($"gpu={new string(Gpu.Where(c => !char.IsControl(c) && c != '=').ToArray()).Trim()}\n");
        sb.Append($"monitor={Math.Max(0, Monitor)}\nbrightness={Math.Clamp(Brightness, 50, 200)}\n");
        sb.Append($"upscaler={(Options.Upscalers.Any(u => u.Value == Upscaler) ? Upscaler : "off")}\nupscale_quality={Math.Clamp(Upscale, 0, 4)}\nsharpness={sharp}\n");
        sb.Append($"language={Language}\n");
        sb.Append($"perf_preset={(PerfPresets.Contains(PerfPreset) ? PerfPreset : "off")}\n");
        sb.Append($"fps_panel={B(FpsPanel)}\nperf_log_light={B(PerfLogLight)}\naniso_from_game={B(AnisoFromGame)}\nvram_upload_ring={B(VramUploadRing)}\nasync_present={B(AsyncPresent)}\n");
        sb.Append(DxcShaders ? "shader_compiler=dxc\n" : "shader_compiler=fxc\n");
        sb.Append($"anisotropy={B(Anisotropy)}\nhide_shader_overlay={B(HideShaderOverlay)}\ntimer={B(Timer)}\nperf_log={B(PerfLog)}\ndraw_workers={B(DrawWorkers)}\ndebug_server={B(DebugServer)}\n");
        sb.Append($"quit_box={B(QuitBox)}\npin_threads={B(PinThreads)}\n");
        // vr and triple stay off in the file: the VR and Triple screens tabs' Play buttons turn them on for their runs.
        sb.Append($"vr=off\nvr_mode={(Options.VrModes.Any(x => x.Value == VrMode) ? VrMode : "cockpit")}\nvr_resolution={RunResolution(VrResolution)}\nvr_pace={B(VrPace)}\n");
        string N(double d) => Math.Round(d, 1).ToString(System.Globalization.CultureInfo.InvariantCulture);
        sb.Append($"triple=0\ntriple_resolution={RunResolution(TripleResolution)}\ntriple_fullscreen={B(TripleFullscreen)}\n");
        sb.Append($"triple_fov={(Options.TripleFov.Any(x => x.Value == TripleFov) ? TripleFov : "0")}\ntriple_mode={(TripleMode == "physical" ? "physical" : "auto")}\n");
        sb.Append($"triple_diag={N(Math.Clamp(TripleDiag, 10, 100))}\ntriple_dist={N(Math.Clamp(TripleDist, 20, 300))}\ntriple_bezel_mm={N(Math.Clamp(TripleBezelMm, 0, 100))}\ntriple_gap_mm={N(Math.Clamp(TripleGapMm, 0, 300))}\n");
        sb.Append($"triple_angle_left={N(Math.Clamp(TripleAngleLeft, 0, 89))}\ntriple_angle_right={N(Math.Clamp(TripleAngleRight, 0, 89))}\n");
        var target = Target(TelemetryTarget ?? "");
        sb.Append($"telemetry_target={target}\ntelemetry={(Telemetry ? target : "off")}\ntelemetry_format={(TelemetryFormat == "fh" ? "fh" : "fm7")}\n");
        sb.Append($"telemetry_hz={(Options.TelemetryRates.Any(x => x.Value == TelemetryHz) ? TelemetryHz : 60)}\n");
        sb.Append($"game_folder={new string(GameFolder.Where(c => !char.IsControl(c)).ToArray()).Trim()}\n");
        sb.Append($"wheel_strength={Math.Clamp(WheelStrength, 0, 100)}\nwheel_spring={Math.Clamp(WheelSpring, 0, 100)}\nwheel_reverse={B(WheelReverse)}\nwheel_rotation={Math.Clamp(WheelRotation, 0, 3600)}\n");
        sb.Append($"ffb_model={(FfbPhysics ? "physics" : "game")}\nsteer_anim={B(SteerAnim)}\nsteer_linear={B(SteerLinear)}\nshifter_clutch={B(ShifterClutch)}\ncar_rotation={Math.Clamp(CarRotation, 0, 3600)}\nbike_rotation={Math.Clamp(BikeRotation, 0, 3600)}\n");
        foreach (var k in FfbKeys) sb.Append($"ffb_{k}={Math.Clamp(Ffb.GetValueOrDefault(k, 100), 0, 200)}\n");
        foreach (var (k, v) in keep) sb.Append($"{k}={v}\n");
        Directory.CreateDirectory(Paths.User);
        File.WriteAllText(Paths.SettingsFile, sb.ToString());
    }

    static string B(bool b) => b ? "1" : "0";

    static List<KeyValuePair<string, string>> Read()
    {
        var list = new List<KeyValuePair<string, string>>();
        if (!File.Exists(Paths.SettingsFile)) return list;
        foreach (var raw in File.ReadAllLines(Paths.SettingsFile))
        {
            var line = raw.Trim();
            int eq = line.IndexOf('=');
            if (line.StartsWith('#') || line.StartsWith(';') || eq <= 0) continue;
            list.Add(new(line[..eq].Trim(), line[(eq + 1)..].Trim()));
        }
        return list;
    }
}

/// <summary>Choices the pages offer.</summary>
public static class Options
{
    // The console's language IDs (XGetLanguage). Only English has been played on PGR3 so far.
    public static readonly (int Value, string Name)[] Languages = [(1, "English"), (3, "Deutsch"), (4, "Français"), (5, "Español"), (6, "Italiano")];
    public static readonly int[] Fps = [30, 60, 120, 144, 165, 240, 360];
    public static readonly (string Value, string Name)[] Aspects = [("auto", "Auto (match resolution)"), ("16:9", "16:9")];
    public static readonly (int Value, string Name)[] Msaa = [(1, "Off"), (2, "2x MSAA"), (4, "4x MSAA")];
    public static readonly (string Value, string Name)[] Aa = [("off", "Off"), ("fxaa", "FXAA (fastest, softest)"), ("smaa", "SMAA (sharp)"), ("cmaa2", "CMAA 2 (sharpest, keeps fine detail)"), ("taa", "TAA (smoothest; can ghost in motion)")];
    public static readonly (string Value, string Name)[] Ssaa = [("1", "Off"), ("1.5", "1.5x (2.25x the pixels)"), ("2", "2x (4x the pixels)")];
    public static readonly (string Value, string Name)[] Upscalers = [("off", "Off (native)"), ("fsr1", "FSR 1 (any graphics card)"), ("fsr3", "FSR 3 (any graphics card)"), ("fsr4", "FSR 4 (RX 9000; else FSR 3)"), ("bilinear", "Bilinear (fastest, softer)"), ("xess", "XeSS (Intel; any recent graphics card)")];
    public static readonly (int Value, string Name)[] Upscale = [(0, "Native (anti-aliasing only)"), (1, "Quality"), (2, "Balanced"), (3, "Performance"), (4, "Ultra performance")];
    public static readonly (int Value, string Name)[] Sharpening = [(0, "Off"), (25, "Low"), (50, "Medium"), (75, "High"), (100, "Maximum")];
    // The VR, Triple screens and Telemetry choices (sessions 7 and 11).
    public static readonly (string Value, string Name)[] VrModes = [("cockpit", "Head-tracked cockpit"), ("stereo", "Stereo cockpit (3D)"), ("screen", "Virtual screen")];
    public static readonly (string Value, string Name)[] TripleFov = [("0", "Auto (the camera's own, narrowed to fit)"), ("20", "20 degrees"), ("25", "25 degrees"), ("30", "30 degrees"), ("35", "35 degrees"), ("40", "40 degrees")];
    public static readonly (string Value, string Name)[] TelemetryFormats = [("fm7", "Forza Motorsport 7 (311 bytes)"), ("fh", "Forza Horizon 4 / 5 (324 bytes)")];
    public static readonly (int Value, string Name)[] TelemetryRates = [(30, "30 a second"), (60, "60 a second"), (120, "120 a second"), (0, "Every frame")];

    /// <summary>Resolutions for the Triple screens tab: the display's modes (an Eyefinity/Surround desktop lists its
    /// whole width) and three of each 16:9 mode side by side.</summary>
    public static List<string> TripleResolutions()
    {
        var set = new HashSet<(int, int)>();
        foreach (var r in Resolutions())
        {
            var p = r.Split('x');
            if (p.Length != 2 || !int.TryParse(p[0], out var w) || !int.TryParse(p[1], out var h)) continue;
            set.Add((w, h));
            if (w * 9 == h * 16) set.Add((w * 3, h));
        }
        return set.Where(m => m.Item1 * 9 >= m.Item2 * 40).OrderBy(m => (long)m.Item1 * m.Item2).Select(m => $"{m.Item1}x{m.Item2}").ToList();
    }

    // ---- Graphics cards (DXGI): the game picks one by a part of its name (REGPU_ADAPTER; settings.ini gpu=).
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct DXGI_ADAPTER_DESC1
    {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Description;
        public uint VendorId, DeviceId, SubSysId, Revision;
        public nuint DedicatedVideoMemory, DedicatedSystemMemory, SharedSystemMemory;
        public uint LuidLow;
        public int LuidHigh;
        public uint Flags;
    }
    [ComImport, Guid("29038f61-3839-4626-91fd-086879011a05"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IDXGIAdapter1
    {
        void SetPrivateData(); void SetPrivateDataInterface(); void GetPrivateData(); void GetParent();
        void EnumOutputs(); void GetDesc(); void CheckInterfaceSupport();
        [PreserveSig] int GetDesc1(out DXGI_ADAPTER_DESC1 desc);
    }
    [ComImport, Guid("770aae78-f26f-4dba-a829-253c83d1b387"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IDXGIFactory1
    {
        void SetPrivateData(); void SetPrivateDataInterface(); void GetPrivateData(); void GetParent();
        void EnumAdapters(); void MakeWindowAssociation(); void GetWindowAssociation(); void CreateSwapChain(); void CreateSoftwareAdapter();
        [PreserveSig] int EnumAdapters1(uint index, out IDXGIAdapter1 adapter);
    }
    [DllImport("dxgi.dll")]
    static extern int CreateDXGIFactory1(ref Guid riid, [MarshalAs(UnmanagedType.Interface)] out IDXGIFactory1 factory);

    public sealed record Gpu(string Name, long MemoryMb);

    public static List<Gpu> Gpus()
    {
        var list = new List<Gpu>();
        try
        {
            var iid = typeof(IDXGIFactory1).GUID;
            if (CreateDXGIFactory1(ref iid, out var factory) != 0) return list;
            for (uint i = 0; factory.EnumAdapters1(i, out var adapter) == 0; i++)
            {
                if (adapter.GetDesc1(out var d) == 0 && (d.Flags & 2 /* software */) == 0 && list.All(g => g.Name != d.Description.Trim()))
                    list.Add(new Gpu(d.Description.Trim(), (long)(d.DedicatedVideoMemory >> 20)));
                Marshal.ReleaseComObject(adapter);
            }
            Marshal.ReleaseComObject(factory);
        }
        catch { }
        return list;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct DEVMODE
    {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmDeviceName;
        public short dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra;
        public int dmFields, dmPositionX, dmPositionY, dmDisplayOrientation, dmDisplayFixedOutput;
        public short dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmFormName;
        public short dmLogPixels;
        public int dmBitsPerPel, dmPelsWidth, dmPelsHeight, dmDisplayFlags, dmDisplayFrequency;
        public int dmICMMethod, dmICMIntent, dmMediaType, dmDitherType, dmReserved1, dmReserved2, dmPanningWidth, dmPanningHeight;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern bool EnumDisplaySettingsW(string? device, int mode, ref DEVMODE dm);

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct DISPLAY_DEVICE
    {
        public int cb;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string DeviceName;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceString;
        public int StateFlags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceID;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceKey;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern bool EnumDisplayDevicesW(string? device, uint index, ref DISPLAY_DEVICE dd, uint flags);

    const string DisplayPrefix = @"\\.\DISPLAY";
    static string? DisplayDevice(int monitor) => monitor > 0 ? DisplayPrefix + monitor : null;

    /// <summary>The connected displays: the number in their Windows device name, and a name with the current size.</summary>
    public static List<(int Number, string Name)> Displays()
    {
        var list = new List<(int, string)>();
        var dd = new DISPLAY_DEVICE { cb = Marshal.SizeOf<DISPLAY_DEVICE>() };
        for (uint i = 0; EnumDisplayDevicesW(null, i, ref dd, 0); i++)
        {
            const int attached = 1, primary = 4;
            if ((dd.StateFlags & attached) == 0 || !dd.DeviceName.StartsWith(DisplayPrefix) || !int.TryParse(dd.DeviceName[DisplayPrefix.Length..], out var n)) continue;
            var mon = new DISPLAY_DEVICE { cb = dd.cb };
            var name = EnumDisplayDevicesW(dd.DeviceName, 0, ref mon, 0) && mon.DeviceString.Length > 0 ? mon.DeviceString : "Display";
            var dm = new DEVMODE { dmSize = (short)Marshal.SizeOf<DEVMODE>() };
            var size = EnumDisplaySettingsW(dd.DeviceName, -1 /* current */, ref dm) ? $", {dm.dmPelsWidth} × {dm.dmPelsHeight}" : "";
            list.Add((n, $"{n}: {name}{size}{((dd.StateFlags & primary) != 0 ? " (main)" : "")}"));
        }
        return list;
    }

    /// <summary>The main display's modes, and the chosen one's, from 1280x720 up, smallest first.</summary>
    public static List<string> Resolutions(int monitor = 0)
    {
        var set = new HashSet<(int, int)> { (1280, 720) };
        var dm = new DEVMODE { dmSize = (short)Marshal.SizeOf<DEVMODE>() };
        foreach (var device in new[] { null, DisplayDevice(monitor) }.Distinct())
        for (int i = 0; EnumDisplaySettingsW(device, i, ref dm); i++)
            if (dm.dmPelsWidth >= 1280 && dm.dmPelsHeight >= 720) set.Add((dm.dmPelsWidth, dm.dmPelsHeight));
        return set.OrderBy(m => (long)m.Item1 * m.Item2).Select(m => $"{m.Item1}x{m.Item2}").ToList();
    }
}

/// <summary>The game folder's default.xex against the one this port is built from: Project Gotham Racing 3 (Europe),
/// default.xex version 0xB (NOTES.md "Game files").</summary>
public static class Xex
{
    public const string Sha256 = "26FB114109F0FA997497C6836385B8AF391DB253D75C08D78D12F4899475A78A";
    static readonly System.Collections.Concurrent.ConcurrentDictionary<string, string> Answers = new();

    static string? Key(string xex)
    {
        try { var fi = new FileInfo(xex); return fi.Exists ? $"{fi.FullName}|{fi.Length}|{fi.LastWriteTimeUtc.Ticks}" : null; }
        catch { return null; }
    }

    static bool Matches(string xex)
    {
        using var f = File.OpenRead(xex);
        var ok = string.Equals(Convert.ToHexString(SHA256.HashData(f)), Sha256, StringComparison.OrdinalIgnoreCase);
        if (Key(xex) is { } key) Answers[key] = ok ? "ok" : "mismatch";
        return ok;
    }

    /// <summary>"ok", "mismatch", "unchecked" or "missing". Reads nothing but file info.</summary>
    public static string Status(string gameDir)
    {
        var key = Key(Path.Combine(gameDir, "default.xex"));
        if (key is null) return "missing";
        return Answers.TryGetValue(key, out var r) ? r : "unchecked";
    }

    public static string CheckNow(string gameDir)
    {
        var xex = Path.Combine(gameDir, "default.xex");
        if (!File.Exists(xex)) return "missing";
        Matches(xex);
        return Status(gameDir);
    }

    public static void Require(string folder)
    {
        var xex = Path.Combine(folder, "default.xex");
        if (!File.Exists(xex)) throw new InvalidDataException("That folder has no default.xex: pick the folder with the extracted disc's files.");
        if (!Matches(xex)) throw new InvalidDataException("That folder's default.xex isn't the one from Project Gotham Racing 3 (Europe).");
    }
}

/// <summary>Starting the game, as play.cmd does.</summary>
public static class Game
{
    public static bool Running => Process.GetProcessesByName("pgr3").Any(p =>
    {
        try { var f = p.MainModule?.FileName; return Paths.AllExes.Any(e => string.Equals(f, Path.GetFullPath(e), StringComparison.OrdinalIgnoreCase)); }
        catch { return true; }
    });

    public static readonly string[] Modes = ["normal", "vr", "triple"];

    /// <summary>Whether this pgr3.exe build can drive a headset: CMake copies openxr_loader.dll beside it when it is built
    /// with OpenXR (thirdparty\openxr); without it ReGPU's VR is a stub that only logs.</summary>
    public static bool VrBuilt => Path.GetDirectoryName(Paths.Exe) is { } dir && File.Exists(Path.Combine(dir, "openxr_loader.dll"));

    /// <summary>Starts pgr3.exe; `extra` adds environment variables for this run (the benchmark's). The caller disposes it.
    /// `mode`: "normal" (the Play tab: no VR, no triple screen), "vr" (the VR tab's headset mode and resolution),
    /// "triple" (the Triple screens tab's resolution and fullscreen).</summary>
    public static Process? Launch(IReadOnlyDictionary<string, string>? extra = null, string? userDir = null, string mode = "normal")
    {
        if (mode == "vr" && !VrBuilt) throw new InvalidOperationException("This pgr3.exe was built without headset support (no openxr_loader.dll beside it).");
        if (!File.Exists(Paths.Exe)) throw new InvalidOperationException($"pgr3.exe isn't at {Paths.Exe}.");
        if (!File.Exists(Path.Combine(Paths.GameDir, "default.xex"))) throw new InvalidOperationException("No game files yet: choose the game folder (the extracted disc) on the Play tab.");
        if (Running) throw new InvalidOperationException("The game is already running.");
        Directory.CreateDirectory(Paths.RunDir);
        // pgr3.exe overwrites pgr3.log: keep the last run's as pgr3.prev.log.
        try { if (File.Exists(Paths.Log)) File.Copy(Paths.Log, Path.ChangeExtension(Paths.Log, ".prev.log"), true); } catch (IOException) { }
        var psi = new ProcessStartInfo(Paths.Exe) { WorkingDirectory = Paths.RunDir, UseShellExecute = false, CreateNoWindow = true };
        psi.ArgumentList.Add(Paths.GameDir);
        psi.Environment["PGR3_USER_DIR"] = userDir ?? Paths.User;
        var settings = GameSettings.Load();
        psi.Environment.Remove("PGR3_PROFILE");
        if (!settings.Anisotropy) psi.Environment["REGPU_NO_ANISO"] = "1";
        if (settings.HideShaderOverlay) psi.Environment["REGPU_NO_OVERLAY"] = "1";
        if (!settings.Timer) psi.Environment["PGR3_NO_TIMER"] = "1";
        if (settings.PerfLog) psi.Environment["REGPU_PERF"] = "1";
        if (settings.DrawWorkers) psi.Environment["PGR3_DRAW_THREAD_PIECES"] = "1";
        if (!settings.QuitBox) psi.Environment["PGR3_NO_QUIT_PROMPT"] = "1";
        if (settings.PinThreads) psi.Environment["PGR3_PIN"] = "auto";
        // This run's mode (the game reads PGR3_VR, PGR3_TRIPLE, PGR3_RESOLUTION and PGR3_FULLSCREEN before settings.ini).
        psi.Environment["PGR3_VR"] = mode == "vr" ? settings.VrMode : "off";
        psi.Environment["PGR3_TRIPLE"] = mode == "triple" ? "1" : "0";
        var res = mode == "vr" ? settings.VrResolution : mode == "triple" ? settings.TripleResolution : "same";
        if (res != "same") psi.Environment["PGR3_RESOLUTION"] = res;
        if (mode == "triple") psi.Environment["PGR3_FULLSCREEN"] = settings.TripleFullscreen ? "1" : "0";
        // The live debug server (127.0.0.1 only, tools\pgr3ctl.ps1); 7341 is left to FM3 builds.
        if (settings.DebugServer)
        {
            psi.Environment["REGPU_DEBUG"] = "1";
            psi.Environment["REGPU_DEBUG_PORT"] = "7342";
        }
        if (extra is not null)
            foreach (var (k, v) in extra) psi.Environment[k] = v;
        return Process.Start(psi);
    }
}

/// <summary>The shader and pipeline caches in the user folder.</summary>
public static class ShaderCache
{
    public sealed record Info(bool Exists, int Shaders, long Bytes, DateTime? Built);

    static readonly string[] Dirs = ["shadercache", "shaders"];
    static readonly string[] Files = ["pipelines.bin", "pipelines-dxil.bin", "pipelines.manifest", "static_shaders.bin"];

    public static Info Get()
    {
        long bytes = 0;
        int count = 0;
        DateTime? built = null;
        foreach (var d in Dirs.Select(d => Path.Combine(Paths.User, d)).Where(Directory.Exists))
            foreach (var f in new DirectoryInfo(d).EnumerateFiles("*", SearchOption.AllDirectories))
            {
                bytes += f.Length;
                if (f.Extension is ".dxbc" or ".dxil" or ".spv" or ".ucode") count++;
            }
        foreach (var f in CacheFiles())
        {
            bytes += f.Length;
            if (f.Name is "pipelines.bin" or "pipelines.manifest") built = f.LastWriteTime;
        }
        return new Info(bytes > 0, count, bytes, built);
    }

    public static void Delete()
    {
        if (Game.Running) throw new InvalidOperationException("Close the game first: it is using the shader cache.");
        foreach (var d in Dirs.Select(d => Path.Combine(Paths.User, d)).Where(Directory.Exists)) Directory.Delete(d, true);
        foreach (var f in CacheFiles()) f.Delete();
    }

    /// <summary>The cache files in the user folder: both renderers' (the Vulkan one's pipeline cache is per GPU:
    /// vk-pipelines-&lt;vendor&gt;-&lt;device&gt;.bin).</summary>
    static IEnumerable<FileInfo> CacheFiles()
    {
        var fixedFiles = Files.Select(f => new FileInfo(Path.Combine(Paths.User, f))).Where(f => f.Exists);
        var vk = Directory.Exists(Paths.User) ? new DirectoryInfo(Paths.User).EnumerateFiles("vk-pipelines-*.bin") : Enumerable.Empty<FileInfo>();
        return fixedFiles.Concat(vk).ToList();
    }
}
