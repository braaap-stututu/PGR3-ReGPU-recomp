using System.Text.Json;
using System.Text.Json.Nodes;

namespace PGR3Launcher;

/// <summary>
/// The page's calls: { id, cmd, args } over the window's message channel (wwwroot/host.js), answered with
/// { id, ok, result | error }; progress as { event, data }. From the FM3 launcher's Bridge.cs. Messages tagged with a
/// frame ({ frame, msg }) are the Controls tab's, for BindingsHost (from the PGR4 launcher).
/// </summary>
public sealed class Bridge
{
    static readonly JsonSerializerOptions Json = new(JsonSerializerDefaults.Web);
    readonly Shell _window;

    /// <summary>The Controls tab's wheel bindings and force feedback.</summary>
    public BindingsHost? Controls { get; init; }

    public Bridge(Shell shell)
    {
        _window = shell;
        shell.OnMessage(OnMessage);
    }

    async void OnMessage(string text)
    {
        JsonNode? msg;
        try { msg = JsonNode.Parse(text); } catch { return; }
        if (msg?["frame"] is not null)
        {
            Controls?.OnMessage(msg["msg"]);
            return;
        }
        var id = msg?["id"]?.GetValue<int>() ?? 0;
        var cmd = msg?["cmd"]?.GetValue<string>() ?? "";
        var args = msg?["args"];
        try
        {
            var result = await Run(cmd, args);
            Post(new { id, ok = true, result });
        }
        catch (Exception ex)
        {
            Post(new { id, ok = false, error = ex.Message });
        }
    }

    void Post(object o) => _window.Send(JsonSerializer.Serialize(o, Json));

    async Task<object?> Run(string cmd, JsonNode? a)
    {
        switch (cmd)
        {
            case "state": return State();
            case "controls.active":
                if (Controls is not null) Controls.Active = a!.GetValue<bool>();
                return null;
            case "save":
                SaveFromPage(a.Deserialize<GameSettings>(Json)!);
                return State();
            // The game folder changes only by a pick or Reset, never by the page's copy of the settings.
            case "game.reset":
                {
                    var s = GameSettings.Load();
                    s.GameFolder = "";
                    s.Save();
                    return State();
                }
            case "game.browse":
                {
                    var picked = await _window.PickFolder("Choose the game folder (the extracted disc, with default.xex)", Directory.Exists(Paths.GameDir) ? Paths.GameDir : null);
                    if (picked is { Length: > 0 })
                    {
                        await Task.Run(() => Xex.Require(picked[0]));
                        var s = GameSettings.Load();
                        s.GameFolder = picked[0];
                        s.Save();
                    }
                    return State();
                }
            case "xex.check":
                await Task.Run(() => Xex.CheckNow(Paths.GameDir));
                return State();
            // mode: "normal" (the Play tab), "vr" or "triple" (those tabs' own Play buttons).
            case "launch":
                {
                    if (a?["settings"].Deserialize<GameSettings>(Json) is { } toSave) SaveFromPage(toSave);
                    var mode = a?["mode"]?.GetValue<string>() ?? "normal";
                    Game.Launch(mode: Game.Modes.Contains(mode) ? mode : "normal")?.Dispose();
                    return null;
                }
            case "benchmark.run":
                {
                    var seconds = a?["seconds"]?.GetValue<int>() ?? 60;
                    var result = await Benchmark.Run(seconds, text => Post(new { @event = "benchmark", data = new { text } }));
                    return new { result, history = Benchmark.List() };
                }
            case "benchmark.list": return Benchmark.List();
            case "shaders.delete":
                ShaderCache.Delete();
                return State();
            case "open":
                {
                    var path = a?.GetValue<string>() switch
                    {
                        "user" => Directory.CreateDirectory(Paths.User).FullName,
                        "install" => Paths.Root,
                        "game" => Paths.GameDir,
                        "log" => Directory.CreateDirectory(Paths.RunDir).FullName,
                        "bench" => Directory.CreateDirectory(Benchmark.Dir).FullName,
                        _ => throw new ArgumentException("Unknown folder."),
                    };
                    Platform.OpenFolder(path);
                    return null;
                }
            default:
                throw new ArgumentException($"Unknown command {cmd}.");
        }
    }

    static void SaveFromPage(GameSettings fromPage)
    {
        var file = GameSettings.Load();
        fromPage.GameFolder = file.GameFolder;
        // The Controls tab's (BindingsHost.cs) are kept as the file has them: the page's copy may be older.
        fromPage.WheelStrength = file.WheelStrength;
        fromPage.WheelSpring = file.WheelSpring;
        fromPage.WheelReverse = file.WheelReverse;
        fromPage.WheelRotation = file.WheelRotation;
        fromPage.FfbPhysics = file.FfbPhysics;
        fromPage.SteerAnim = file.SteerAnim;
        fromPage.SteerLinear = file.SteerLinear;
        fromPage.ShifterClutch = file.ShifterClutch;
        fromPage.CarRotation = file.CarRotation;
        fromPage.BikeRotation = file.BikeRotation;
        fromPage.Ffb = file.Ffb;
        fromPage.Save();
    }

    // The game's title icon, made from the game folder's default.xex once (GameIcon.cs; tried once per game folder).
    string? _iconTried;
    void EnsureIcon()
    {
        var bundled = File.Exists(Path.Combine(AppContext.BaseDirectory, "pgr3.ico"));
        if (bundled || GameIcon.Ready || _iconTried == Paths.GameDir) return;
        _iconTried = Paths.GameDir;
        if (!GameIcon.Ensure(Paths.GameDir)) return;
        _window.SetIcon(GameIcon.Ico);
        Post(new { @event = "icon" });
    }

    object State()
    {
        EnsureIcon();
        var settings = GameSettings.Load();
        return new
        {
            settings,
            version = System.Reflection.CustomAttributeExtensions.GetCustomAttribute<System.Reflection.AssemblyInformationalVersionAttribute>(typeof(Bridge).Assembly)?.InformationalVersion.Split('+')[0] ?? "0.0.0",
            paths = new { root = Paths.Root, user = Paths.User, exe = Paths.Exe, gameDefault = Paths.GameDirDefault, gameDir = Paths.GameDir, gameFromEnv = Paths.GameDirFromEnv, log = Paths.Log },
            checks = new
            {
                exe = File.Exists(Paths.Exe),
                vulkan = File.Exists(Paths.ExeFor("vulkan")),
                d3d12 = File.Exists(Paths.ExeFor("d3d12")),
                exeFromEnv = Environment.GetEnvironmentVariable("PGR3_EXE") is { Length: > 0 },
                game = File.Exists(Path.Combine(Paths.GameDir, "default.xex")),
                xex = Xex.Status(Paths.GameDir),
                running = Game.Running,
                benchmark = Benchmark.Available,
                openxr = Game.VrBuilt,
            },
            options = new
            {
                resolutions = Options.Resolutions(GameSettings.Load().Monitor),
                monitors = Options.Displays().Select(d => new { value = d.Number, name = d.Name }),
                gpus = Options.Gpus().Select(g => new { value = g.Name, name = g.MemoryMb >= 1024 ? $"{g.Name} ({g.MemoryMb / 1024.0:0.#} GB)" : $"{g.Name} (uses system memory)" }),
                aspects = Options.Aspects.Select(x => new { value = x.Value, name = x.Name }),
                fps = Options.Fps,
                msaa = Options.Msaa.Select(x => new { value = x.Value, name = x.Name }),
                aa = Options.Aa.Select(x => new { value = x.Value, name = x.Name }),
                ssaa = Options.Ssaa.Select(x => new { value = x.Value, name = x.Name }),
                upscalers = Options.Upscalers.Select(x => new { value = x.Value, name = x.Name }),
                upscale = Options.Upscale.Select(x => new { value = x.Value, name = x.Name }),
                sharpening = Options.Sharpening.Select(x => new { value = x.Value, name = x.Name }),
                languages = Options.Languages.Select(x => new { value = x.Value, name = x.Name }),
                vrModes = Options.VrModes.Select(x => new { value = x.Value, name = x.Name }),
                tripleFov = Options.TripleFov.Select(x => new { value = x.Value, name = x.Name }),
                tripleResolutions = Options.TripleResolutions(),
                telemetryFormats = Options.TelemetryFormats.Select(x => new { value = x.Value, name = x.Name }),
                telemetryRates = Options.TelemetryRates.Select(x => new { value = x.Value, name = x.Name }),
            },
            shaders = ShaderCache.Get(),
        };
    }
}
