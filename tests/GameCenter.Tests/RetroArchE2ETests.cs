using System.Diagnostics;
using System.Text;
using System.Text.RegularExpressions;
using GameCenter.Core.Config;
using GameCenter.Core.Data;
using GameCenter.Core.Emulation;
using GameCenter.Core.Scanning;
using Xunit.Abstractions;

namespace GameCenter.Tests;

/// <summary>
/// Kiểm thử đầu-cuối với RetroArch + Beetle PSX HW thật (docs/bao-toan-save.md, mục Kiểm thử).
/// Chỉ chạy khi có biến môi trường GAMECENTER_E2E_APPDIR trỏ tới thư mục cài Game Center (có Emulators/RetroArch):
///   $env:GAMECENTER_E2E_APPDIR = "C:\GameCenter"; dotnet test --filter E2E
/// Ảnh đĩa là đĩa PS1 giả tự tạo (không cần game thật). Mỗi lần chạy RetroArch hiện cửa sổ vài giây rồi tự thoát
/// (--max-frames, tắt vsync và âm thanh). Log RetroArch chép ra GAMECENTER_E2E_LOGDIR nếu đặt.
/// </summary>
public class RetroArchE2ETests
{
    private const string Beetle = "Beetle PSX HW";
    /// <summary>Cài đặt dùng cho mọi lần chạy (chơi trong cửa sổ để không che màn hình).</summary>
    private static readonly AppSettings Settings = new() { Fullscreen = false };
    private readonly ITestOutputHelper _out;

    public RetroArchE2ETests(ITestOutputHelper output) => _out = output;

    private static string? AppDir()
    {
        var dir = Environment.GetEnvironmentVariable("GAMECENTER_E2E_APPDIR");
        return !string.IsNullOrWhiteSpace(dir) && Directory.Exists(Path.Combine(dir, "Emulators")) ? dir : null;
    }

    /// <summary>Thẻ nhớ PS1 128 KB có dấu để nhận ra.</summary>
    private static byte[] Card(string marker)
    {
        var b = new byte[128 * 1024];
        b[0] = (byte)'M';
        b[1] = (byte)'C';
        Encoding.ASCII.GetBytes(marker.PadRight(32)).CopyTo(b, 0x2000);
        return b;
    }

    private static string MarkerOf(string srm) => Encoding.ASCII.GetString(File.ReadAllBytes(srm), 0x2000, 32).Trim();

    /// <summary>Chạy RetroArch đúng lệnh Game Center tạo, thêm cấu hình test; chờ tự thoát. Trả về log.</summary>
    /// <param name="vulkan">Kết quả kiểm tra Vulkan dùng để ghi cấu hình; null: kiểm tra trên máy này như Game Center.</param>
    private string Launch(AppPaths paths, ProcessStartInfo psi, string extraCfg = "", bool? vulkan = null)
    {
        // Như Game Center: ghi lại cấu hình chuẩn trước mỗi lần chạy (RetroArch lưu cả giá trị --appendconfig khi thoát)
        if (vulkan is { } v) RetroArchConfig.Write(paths, Settings, v);
        else RetroArchConfig.Write(paths, Settings);
        var testCfg = Path.Combine(paths.ConfigDir, "e2e.cfg");
        File.WriteAllText(testCfg,
            "audio_enable = \"false\"\n" +
            "video_vsync = \"false\"\n" +          // chạy không chờ màn hình: đủ số khung hình nhanh kể cả khi cửa sổ bị che
            "video_window_save_positions = \"false\"\n" +
            // Máy không có card đồ họa (CI): chọn driver hình chạy được, ví dụ d3d11 (Windows dùng WARP)
            (Environment.GetEnvironmentVariable("GAMECENTER_E2E_VIDEO_DRIVER") is { Length: > 0 } video ? $"video_driver = \"{video}\"\n" : "") +
            extraCfg);
        var log = Path.Combine(paths.LogsDir, $"retroarch-{Guid.NewGuid():N}.log");
        // Ghép cấu hình test bằng đúng hàm app dùng (gộp với --appendconfig "Chơi tiếp" / thư mục save riêng nếu có)
        EmulatorLauncher.AddAppendConfigs(psi, new[] { testCfg });
        psi.ArgumentList.Insert(0, "--verbose");
        psi.ArgumentList.Insert(1, "--log-file");
        psi.ArgumentList.Insert(2, log);
        psi.ArgumentList.Insert(3, "--max-frames=600");
        _out.WriteLine("RUN " + string.Join(" ", psi.ArgumentList.Select(a => $"\"{a}\"")));

        using var p = Process.Start(psi)!;
        bool exited = p.WaitForExit(120_000);
        if (!exited) p.Kill();
        p.WaitForExit();
        var text = File.Exists(log) ? File.ReadAllText(log) : "";
        if (Environment.GetEnvironmentVariable("GAMECENTER_E2E_LOGDIR") is { Length: > 0 } keep)
        {
            Directory.CreateDirectory(keep);
            File.WriteAllText(Path.Combine(keep, $"{DateTime.Now:HHmmss-fff}.log"), text);
        }
        foreach (var line in text.Split('\n').Where(l => Regex.IsMatch(l, @"\[(Disc|SRAM|State|Disk index file|Runtime)\]|libretro INFO\] Loading|ERROR")))
            _out.WriteLine("  | " + line.TrimEnd());
        Assert.True(exited, "RetroArch không tự thoát. Log:\n" + string.Join("\n", text.Split('\n').TakeLast(40)));
        Assert.DoesNotContain("Failed to load content", text);
        return text;
    }

    private (AppPaths Paths, GameDatabase Db, GameRecord Game, EmulatorLauncher Launcher) Setup(TestEnv env, string appDir)
    {
        var paths = new AppPaths(appDir, env.Root);
        paths.EnsureDataFolders();
        foreach (var n in new[] { 1, 2 })
        {
            env.File($"PS1/E2E Game (Disc {n}).bin", TestEnv.Ps1Disc());
            env.Text($"PS1/E2E Game (Disc {n}).cue", $"FILE \"E2E Game (Disc {n}).bin\" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n");
        }
        var db = new GameDatabase(paths.DatabaseFile);
        db.Initialize(env.Catalog);
        db.ApplyScan(env.Scan());
        var game = db.GetGames().Single();
        var settings = Settings;
        RetroArchConfig.Write(paths, settings);
        return (paths, db, game, new EmulatorLauncher(paths, env.Catalog, settings));
    }

    /// <summary>Đĩa đang trong khay theo log RetroArch: "[Disc] ...: 2/2 - E2E Game (Disc 2)".</summary>
    private static string? DiscInTray(string log) =>
        Regex.Matches(log, @"\[Disc\][^\n]*?(\d+/\d+)").Select(m => m.Groups[1].Value).LastOrDefault();

    [Fact]
    public void E2E_MultiDisc_LoadsM3u_SharesMemoryCard_ResumesOnLastDisc()
    {
        if (AppDir() is not { } appDir) { _out.WriteLine("Bỏ qua: chưa đặt GAMECENTER_E2E_APPDIR"); return; }
        using var env = new TestEnv();
        var (paths, db, game, launcher) = Setup(env, appDir);
        Assert.Equal(2, game.DiscCount);
        Assert.EndsWith("E2E Game.m3u", game.LaunchFile);

        // Bản cũ: đã chơi đĩa 1 riêng lẻ, thẻ nhớ "E2E Game (Disc 1).srm"
        db.MarkPlayed(game.Id);
        game = db.GetGames().Single();
        var saves = Path.Combine(paths.SavesDir, Beetle);
        var oldSrm = Path.Combine(saves, "E2E Game (Disc 1).srm");
        Directory.CreateDirectory(saves);
        File.WriteAllBytes(oldSrm, Card("SAVE-TU-DIA-1"));

        var plan = launcher.Plan(game);
        Assert.Equal(LaunchProblem.None, plan.Problem);
        var guard = new SaveGuard(paths);
        var loc = guard.Locate(game, db.GetGames(includeMissing: true), env.Catalog);
        Assert.False(loc.PerGame);
        guard.PrepareForLaunch(db, game, loc);
        var launchFile = game.LaunchFile;
        var srm = Path.Combine(saves, "E2E Game.srm");
        Assert.Equal("SAVE-TU-DIA-1", MarkerOf(srm));

        // Lần 1: RetroArch nạp playlist 2 đĩa, bắt đầu ở đĩa 1
        var log = Launch(paths, plan.StartInfo!);
        Assert.Contains("E2E Game.m3u", log);
        Assert.Contains("SET_DISK_CONTROL_EXT_INTERFACE", log);            // core hỗ trợ đổi đĩa
        Assert.Equal("1/2", DiscInTray(log));
        Assert.Contains("[SRAM]", log);
        // Thẻ nhớ dùng chung theo tên playlist, dữ liệu giữ nguyên; thẻ nhớ cũ không bị đụng, không có thẻ riêng cho đĩa 2
        Assert.Equal("SAVE-TU-DIA-1", MarkerOf(srm));
        Assert.Equal("SAVE-TU-DIA-1", MarkerOf(oldSrm));
        Assert.Empty(Directory.GetFiles(saves, "E2E Game (Disc 2)*"));
        Assert.NotEmpty(guard.ListBackups(loc));
        Assert.NotNull(new SaveStateService(paths.StatesDir).FindAutoState(launchFile));

        // Người chơi đổi sang đĩa 2 rồi thoát: RetroArch ghi đĩa đang dùng vào "E2E Game.ldci".
        // Sửa đúng file RetroArch vừa ghi sang đĩa 2 → lần sau phải mở lại ở đĩa 2, vẫn cùng thẻ nhớ.
        var ldci = Path.Combine(saves, "E2E Game.ldci");
        Assert.True(File.Exists(ldci));
        var index = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(ldci))!;
        Assert.Equal(0, (int)index["image_index"]!);
        index["image_index"] = 1;
        index["image_path"] = File.ReadAllLines(game.LaunchFile)[1];   // RetroArch kiểm tra cả số đĩa lẫn đường dẫn
        File.WriteAllText(ldci, index.ToJsonString(new System.Text.Json.JsonSerializerOptions
            { WriteIndented = true, Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping }));
        log = Launch(paths, launcher.Plan(game).StartInfo!);
        Assert.Equal("2/2", DiscInTray(log));
        Assert.Equal("SAVE-TU-DIA-1", MarkerOf(srm));
        Assert.Empty(Directory.GetFiles(saves, "E2E Game (Disc 2)*"));
    }

    /// <summary>
    /// "Chơi tiếp" nạp save state cũ: state của Beetle chứa cả thẻ nhớ. Có block_sram_overwrite thì thẻ nhớ trên ổ
    /// (bản mới nhất) được giữ; không có thì thẻ nhớ có thể bị kéo về lúc chụp state.
    /// </summary>
    [Fact]
    public void E2E_ResumeOldState_DoesNotRollBackMemoryCard()
    {
        if (AppDir() is not { } appDir) { _out.WriteLine("Bỏ qua: chưa đặt GAMECENTER_E2E_APPDIR"); return; }
        using var env = new TestEnv();
        var (paths, _, game, launcher) = Setup(env, appDir);
        var srm = Path.Combine(paths.SavesDir, Beetle, "E2E Game.srm");
        Directory.CreateDirectory(Path.GetDirectoryName(srm)!);

        // Lần 1: thẻ nhớ "A", thoát → RetroArch chụp chỗ đang chơi (state chứa thẻ nhớ "A")
        File.WriteAllBytes(srm, Card("A-LUC-CHUP-STATE"));
        Launch(paths, launcher.Plan(game).StartInfo!);
        Assert.NotNull(new SaveStateService(paths.StatesDir).FindAutoState(game.LaunchFile));
        Assert.Equal("A-LUC-CHUP-STATE", MarkerOf(srm));

        string ResumeWith(bool block)
        {
            // Sau đó người chơi save trong game (thẻ nhớ "B") nhưng chọn không lưu chỗ đang chơi
            File.WriteAllBytes(srm, Card("B-SAVE-MOI-NHAT"));
            var psi = launcher.Plan(game).StartInfo!;
            var resume = Path.Combine(paths.ConfigDir, "resume.cfg");
            File.WriteAllText(resume, "savestate_auto_load = \"true\"\n");
            EmulatorLauncher.AddAppendConfigs(psi, new[] { resume });
            var log = Launch(paths, psi, $"block_sram_overwrite = \"{(block ? "true" : "false")}\"\nsavestate_auto_save = \"false\"\n");
            Assert.Matches(@"\[State\][^\n]*(state\.auto)", log);   // đã thật sự nạp chỗ đang chơi
            return MarkerOf(srm);
        }

        // Cấu hình cũ (0.2.0) để đối chứng: ghi lại kết quả
        _out.WriteLine("block_sram_overwrite=false → thẻ nhớ sau khi chơi tiếp: " + ResumeWith(block: false));
        // Cấu hình Game Center hiện tại (chặn ghi đè): thẻ nhớ giữ bản mới nhất "B"
        Assert.Equal("B-SAVE-MOI-NHAT", ResumeWith(block: true));
    }

    /// <summary>
    /// Máy không có driver Vulkan nhưng có file vulkan-1.dll (máy ảo, Remote Desktop, card cũ — máy Windows sạch của CI):
    /// giả bằng cách trỏ bộ nạp Vulkan tới driver không tồn tại. Cấu hình cũ (thấy vulkan-1.dll là chọn Vulkan) làm
    /// RetroArch thoát ngay "Cannot open video driver"; Game Center giờ kiểm tra Vulkan thật (VulkanProbe) → Direct3D 11
    /// + Beetle phần mềm → game PS1 vẫn chạy.
    /// </summary>
    [Fact]
    public void E2E_NoVulkanDriver_Ps1StillStarts()
    {
        if (AppDir() is not { } appDir) { _out.WriteLine("Bỏ qua: chưa đặt GAMECENTER_E2E_APPDIR"); return; }
        if (!OperatingSystem.IsWindows()) return;
        using var env = new TestEnv();
        var (paths, _, game, launcher) = Setup(env, appDir);
        ProcessStartInfo NoVulkan()
        {
            var psi = launcher.Plan(game).StartInfo!;
            psi.Environment["VK_DRIVER_FILES"] = Path.Combine(env.Root, "khong-co-driver.json");
            psi.Environment["VK_ICD_FILENAMES"] = Path.Combine(env.Root, "khong-co-driver.json");
            return psi;
        }

        // Đối chứng: cấu hình cũ chọn Vulkan → RetroArch không mở được hình
        var old = Launch(paths, NoVulkan(), vulkan: true);
        _out.WriteLine("Cấu hình cũ: " + (old.Contains("Cannot open video driver") ? "không mở được hình (lỗi cũ tái hiện được)" : "vẫn chạy"));

        var log = Launch(paths, NoVulkan(), vulkan: false);
        Assert.DoesNotContain("Cannot open video driver", log);
        Assert.Matches(@"\[Disc\][^\n]*1/2", log);                     // game PS1 đã chạy
        Assert.Contains("d3d11", log, StringComparison.OrdinalIgnoreCase);
    }

    /// <summary>
    /// PS2 với BIOS của dự án trong bộ cài và đúng bản core trong bộ cài: BIOS phải khởi động, đọc đĩa và chạy được game.
    /// Core luôn là bản mới nhất lúc đóng gói, nên một thay đổi của core có thể làm hỏng PS2 mà mã của dự án không đổi:
    /// 0.5.1 bị đúng như vậy (core từ 11/12/2026 không tự ánh xạ RAM, mọi game đứng ở màn hình đen).
    /// Game là file tự tạo (<see cref="Fake.Ps2Program"/>), dấu của nó được tìm trong RAM ghi ở save state lúc thoát.
    /// </summary>
    [Fact]
    public void E2E_Ps2_ProjectBiosStartsAGame()
    {
        if (AppDir() is not { } appDir) { _out.WriteLine("Bỏ qua: chưa đặt GAMECENTER_E2E_APPDIR"); return; }
        using var env = new TestEnv();
        var paths = new AppPaths(appDir, env.Root);
        paths.EnsureDataFolders();
        if (!File.Exists(paths.CorePath("pcsx2_libretro.dll"))) { _out.WriteLine("Bỏ qua: thư mục cài không có core PS2"); return; }
        env.File("PS2/E2E PS2.iso", Fake.Disc(Fake.Ps2Cnf, raw: false, program: Fake.Ps2Program()));
        var db = new GameDatabase(paths.DatabaseFile);
        db.Initialize(env.Catalog);
        db.ApplyScan(env.Scan());
        var game = db.GetGames().Single();
        Assert.Equal("PS2", game.Platform);

        // Như Game Center trước khi mở game PS2
        SystemAssets.Install(paths);
        Assert.Equal(Ps2Bios.ProjectFile, Ps2Bios.Choose(paths.BiosDir));
        // Dựng hình bằng CPU: máy CI không có card đồ họa
        RetroArchConfig.Write(paths, Settings);
        File.AppendAllText(paths.CoreOptionsCfg, "pcsx2_renderer = \"Software (SW)\"\n");
        var plan = new EmulatorLauncher(paths, env.Catalog, Settings).Plan(game);
        Assert.Equal(LaunchProblem.None, plan.Problem);
        Launch(paths, plan.StartInfo!, "savestate_auto_save = \"true\"\nsavestate_file_compression = \"false\"\n");

        var state = Directory.GetFiles(paths.StatesDir, "*.auto", SearchOption.AllDirectories).Single();
        var ram = File.ReadAllBytes(state);
        _out.WriteLine($"{Path.GetFileName(state)}: {ram.Length} byte");
        if (ram.AsSpan().IndexOf(Encoding.ASCII.GetBytes(Fake.Ps2ProgramMark)) >= 0) return;
        // Nhật ký của BIOS nằm trong RAM, ngay sau dòng đầu tiên nó in
        int log = ram.AsSpan().IndexOf("kernel EE khoi dong\nIOP"u8);
        Assert.Fail(log < 0
            ? "Không thấy nhật ký của BIOS trong save state: BIOS chưa chạy, hoặc core đổi định dạng save state"
            : "Game PS2 không chạy được. Nhật ký của BIOS:\n" + Encoding.ASCII.GetString(ram, log, Math.Min(4000, ram.Length - log)).Split('\0')[0]);
    }

    /// <summary>ROM Game Boy giả có pin lưu (MBC1 + RAM 8 KB + pin) để core tạo SRAM (.srm).</summary>
    private static byte[] GbRomWithBattery()
    {
        var b = new byte[0x8000];
        new byte[] { 0xCE, 0xED, 0x66, 0x66, 0xCC, 0x0D, 0x00, 0x0B }.CopyTo(b, 0x104);
        Encoding.ASCII.GetBytes("E2E SRAM").CopyTo(b, 0x134);
        b[0x147] = 0x03; // MBC1 + RAM + BATTERY
        b[0x149] = 0x02; // RAM 8 KB
        byte x = 0;
        for (int i = 0x134; i <= 0x14C; i++) x = (byte)(x - b[i] - 1);
        b[0x14D] = x;
        return b;
    }

    private static byte[] Sram(string marker)
    {
        var b = new byte[8 * 1024];
        Encoding.ASCII.GetBytes(marker.PadRight(32)).CopyTo(b, 0x100);
        return b;
    }

    /// <summary>
    /// Máy băng (Game Boy, Gambatte): save state chứa cả SRAM. Người chơi save trong game sau lần lưu chỗ đang chơi,
    /// rồi bấm "Chơi tiếp": không chặn thì SRAM bị kéo về lúc chụp state và ghi đè mất save trong game mới nhất.
    /// </summary>
    [Fact]
    public void E2E_Cartridge_ResumeOldState_KeepsNewestInGameSave()
    {
        if (AppDir() is not { } appDir) { _out.WriteLine("Bỏ qua: chưa đặt GAMECENTER_E2E_APPDIR"); return; }
        using var env = new TestEnv();
        var paths = new AppPaths(appDir, env.Root);
        paths.EnsureDataFolders();
        var rom = env.File("GB/E2E Cart.gb", GbRomWithBattery());
        var settings = Settings;
        RetroArchConfig.Write(paths, settings);
        var launcher = new EmulatorLauncher(paths, env.Catalog, settings);
        var game = new GameRecord { Id = 1, Platform = "GB", LaunchFile = rom, SourceFile = rom, Title = "E2E Cart" };
        Assert.Equal(LaunchProblem.None, launcher.Plan(game).Problem);

        // Lần 1: core tạo SRAM; tìm đúng thư mục core RetroArch dùng
        Launch(paths, launcher.Plan(game).StartInfo!);
        var srm = Directory.GetFiles(paths.SavesDir, "E2E Cart.srm", SearchOption.AllDirectories).Single();
        _out.WriteLine("SRAM: " + srm);

        // Lần 2: SRAM "A", thoát → chỗ đang chơi chụp lúc SRAM là "A"
        File.WriteAllBytes(srm, Sram("A-LUC-CHUP-STATE"));
        Launch(paths, launcher.Plan(game).StartInfo!);
        Assert.NotNull(new SaveStateService(paths.StatesDir).FindAutoState(rom));
        string Marker() => Encoding.ASCII.GetString(File.ReadAllBytes(srm), 0x100, 32).Trim();
        Assert.Equal("A-LUC-CHUP-STATE", Marker());

        string ResumeWith(bool block)
        {
            File.WriteAllBytes(srm, Sram("B-SAVE-MOI-NHAT"));      // save trong game mới nhất
            var psi = launcher.Plan(game).StartInfo!;
            var resume = Path.Combine(paths.ConfigDir, "resume.cfg");
            File.WriteAllText(resume, "savestate_auto_load = \"true\"\n");
            EmulatorLauncher.AddAppendConfigs(psi, new[] { resume });
            var log = Launch(paths, psi, $"block_sram_overwrite = \"{(block ? "true" : "false")}\"\nsavestate_auto_save = \"false\"\n");
            Assert.Matches(@"\[State\][^\n]*(state\.auto)", log);
            return Marker();
        }

        var unprotected = ResumeWith(block: false);
        _out.WriteLine("block_sram_overwrite=false (0.2.0) → SRAM sau khi chơi tiếp: " + unprotected);
        Assert.Equal("B-SAVE-MOI-NHAT", ResumeWith(block: true));
        // Không có file thống kê thời gian chơi trong thư mục cài đặt
        Assert.Empty(Directory.Exists(Path.Combine(appDir, "Emulators", "RetroArch", "playlists", "logs"))
            ? Directory.GetFiles(Path.Combine(appDir, "Emulators", "RetroArch", "playlists", "logs"), "E2E*", SearchOption.AllDirectories)
            : Array.Empty<string>());
    }

    /// <summary>
    /// Hai game trùng tên file chạy (bản Việt hóa và bản gốc đều là "LOD.cue"; hai ROM "game.gb"): trước đây dùng chung
    /// và ghi đè save của nhau. Nay game thêm sau lưu ở Saves/_PerGame/&lt;id&gt;/ qua --appendconfig, file game giữ nguyên.
    /// </summary>
    [Fact]
    public void E2E_SameFileName_EachGameKeepsItsOwnSave()
    {
        if (AppDir() is not { } appDir) { _out.WriteLine("Bỏ qua: chưa đặt GAMECENTER_E2E_APPDIR"); return; }
        using var env = new TestEnv();
        var paths = new AppPaths(appDir, env.Root);
        paths.EnsureDataFolders();
        foreach (var v in new[] { "LOD (USA)", "LOD (VN)" })
        {
            env.File($"PS1/{v}/LOD.bin", TestEnv.Ps1Disc());
            env.Text($"PS1/{v}/LOD.cue", "FILE \"LOD.bin\" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n");
            env.File($"GB/{v}/game.gb", GbRomWithBattery());
        }
        var db = new GameDatabase(paths.DatabaseFile);
        db.Initialize(env.Catalog);
        db.ApplyScan(env.Scan());
        var settings = Settings;
        RetroArchConfig.Write(paths, settings);
        var launcher = new EmulatorLauncher(paths, env.Catalog, settings);
        var guard = new SaveGuard(paths);
        var all = db.GetGames(includeMissing: true);
        Assert.Equal(4, all.Count);

        foreach (var (platform, coreDir, marker) in new[] { ("PS1", Beetle, 0x2000), ("GB", "Gambatte", 0x100) })
        {
            var games = all.Where(g => g.Platform == platform).OrderBy(g => g.Id).ToList();
            var locs = games.Select(g => guard.Locate(g, all, env.Catalog)).ToList();
            Assert.False(locs[0].PerGame);
            Assert.True(locs[1].PerGame);

            // Mỗi game có save riêng với nội dung riêng
            for (int i = 0; i < 2; i++)
            {
                var srm = Path.Combine(locs[i].SavesDir, coreDir, locs[i].ContentName + ".srm");
                Directory.CreateDirectory(Path.GetDirectoryName(srm)!);
                var data = platform == "PS1" ? Card($"SAVE-CUA-{games[i].Title}") : Sram($"SAVE-CUA-{games[i].Title}");
                File.WriteAllBytes(srm, data);
            }
            for (int i = 0; i < 2; i++)
            {
                guard.PrepareForLaunch(db, games[i], locs[i]);
                var psi = launcher.Plan(games[i]).StartInfo!;
                Assert.Equal(games[i].LaunchFile, psi.ArgumentList[^1]);           // file game giữ nguyên
                if (SaveGuard.AppendConfig(locs[i]) is { } perGame)
                {
                    var cfg = Path.Combine(paths.ConfigDir, "save-dir.cfg");
                    File.WriteAllText(cfg, perGame);
                    EmulatorLauncher.AddAppendConfigs(psi, new[] { cfg });
                }
                var log = Launch(paths, psi);
                Assert.Contains(Path.Combine(locs[i].SavesDir, coreDir, locs[i].ContentName + ".srm"), log);   // RetroArch ghi đúng chỗ
            }
            for (int i = 0; i < 2; i++)
            {
                var srm = Path.Combine(locs[i].SavesDir, coreDir, locs[i].ContentName + ".srm");
                Assert.Equal($"SAVE-CUA-{games[i].Title}", Encoding.ASCII.GetString(File.ReadAllBytes(srm), marker, 32).Trim());
                Assert.NotNull(new SaveStateService(locs[i].StatesDir).FindAutoState(games[i].LaunchFile));
            }
        }
    }

    /// <summary>
    /// Nâng cấp trên bản sao dữ liệu thật của bản cũ (checklist 4.3, mục đầu):
    ///   $env:GAMECENTER_E2E_UPGRADE_FROM = "$env:USERPROFILE\GameCenter"   (thư mục dữ liệu của bản cũ)
    /// Chép sang thư mục tạm có dấu tiếng Việt, đổi đường dẫn trong database và trong .cue / .m3u tự sinh sang chỗ mới
    /// (như khi nâng cấp tại chỗ), rồi mở bằng bản mới. Bản gốc không bị đụng tới.
    /// - Mọi game còn nguyên: id, hệ máy, file chạy (tên save), yêu thích, số lần chơi, lần chơi cuối; không có bản trùng.
    /// - Quét và chuẩn bị chơi không làm mất nội dung save / chỗ đang chơi nào: mỗi file cũ còn nguyên chỗ cũ,
    ///   hoặc (nếu được thay bằng save mới hơn của tên cũ) nằm trong bản sao lưu.
    /// - Có GAMECENTER_E2E_APPDIR: chạy từng game có save bằng RetroArch thật → RetroArch nạp đúng file save, save còn nguyên;
    ///   game có chỗ đang chơi thì "Chơi tiếp" nạp được.
    /// </summary>
    [Fact]
    public void E2E_UpgradeFromExistingDataCopy()
    {
        var from = Environment.GetEnvironmentVariable("GAMECENTER_E2E_UPGRADE_FROM");
        if (string.IsNullOrWhiteSpace(from) || !File.Exists(Path.Combine(from, "Database", "games.db")))
        {
            _out.WriteLine("Bỏ qua: chưa đặt GAMECENTER_E2E_UPGRADE_FROM");
            return;
        }
        from = Path.GetFullPath(from).TrimEnd(Path.DirectorySeparatorChar);
        using var env = new TestEnv();
        var copy = Path.Combine(Path.GetDirectoryName(env.Root)!, "Bản sao dữ liệu");

        // 1. Chép (trừ Logs), đổi đường dẫn tuyệt đối sang chỗ mới
        foreach (var f in Directory.EnumerateFiles(from, "*", SearchOption.AllDirectories))
        {
            var rel = Path.GetRelativePath(from, f);
            if (rel.StartsWith("Logs" + Path.DirectorySeparatorChar)) continue;
            Directory.CreateDirectory(Path.GetDirectoryName(Path.Combine(copy, rel))!);
            File.Copy(f, Path.Combine(copy, rel));
        }
        var dbFile = Path.Combine(copy, "Database", "games.db");
        using (var c = new Microsoft.Data.Sqlite.SqliteConnection($"Data Source={dbFile};Pooling=False"))
        {
            c.Open();
            using var cmd = c.CreateCommand();
            cmd.CommandText = """
                UPDATE games SET launch_file = replace(launch_file, $a, $b), source_file = replace(source_file, $a, $b),
                    folder_path = replace(folder_path, $a, $b), cover_path = replace(cover_path, $a, $b);
                UPDATE discs SET file_path = replace(file_path, $a, $b);
                """;
            cmd.Parameters.AddWithValue("$a", from);
            cmd.Parameters.AddWithValue("$b", copy);
            cmd.ExecuteNonQuery();
        }
        foreach (var f in Directory.EnumerateFiles(Path.Combine(copy, "Playlists"), "*", SearchOption.AllDirectories)
                     .Where(f => Path.GetExtension(f) is ".cue" or ".m3u"))
            File.WriteAllText(f, File.ReadAllText(f).Replace(from, copy), new UTF8Encoding(false));

        // 2. Trạng thái trước khi mở bằng bản mới
        var before = new List<(long Id, string Platform, string Launch, bool Fav, long Plays, string? Last, string Status)>();
        using (var c = new Microsoft.Data.Sqlite.SqliteConnection($"Data Source={dbFile};Pooling=False"))
        {
            c.Open();
            using var cmd = c.CreateCommand();
            cmd.CommandText = "SELECT id, platform, launch_file, is_favorite, play_count, last_played_at, scan_status FROM games";
            using var r = cmd.ExecuteReader();
            while (r.Read())
                before.Add((r.GetInt64(0), r.GetString(1), r.GetString(2), r.GetInt64(3) != 0, r.GetInt64(4), r.IsDBNull(5) ? null : r.GetString(5), r.GetString(6)));
        }
        static string Hash(string f) => Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(f)));
        var saveDirs = new[] { "Saves", "States", Path.Combine("BIOS", "pcsx2", "memcards") }.Select(d => Path.Combine(copy, d)).Where(Directory.Exists).ToList();
        var saves = saveDirs.SelectMany(d => Directory.EnumerateFiles(d, "*", SearchOption.AllDirectories))
            .ToDictionary(f => f, Hash);
        _out.WriteLine($"Bản cũ: {before.Count} game, {saves.Count} file save / chỗ đang chơi");

        // 3. Mở bằng bản mới: tạo bảng mới, quét lại
        var paths = new AppPaths(AppDir() ?? env.Paths.AppDir, copy);
        paths.EnsureDataFolders();
        var db = new GameDatabase(paths.DatabaseFile);
        db.Initialize(env.Catalog);
        var scanner = new GameScanner(env.Catalog, paths.GamesDir, paths.PlaylistsDir, paths.BiosDir);
        _out.WriteLine("Quét: " + db.ApplyScan(scanner.Scan()));
        var after = db.GetGames(includeMissing: true).ToDictionary(g => g.Id);
        foreach (var b in before.Where(b => b.Status != ScanStatus.Missing))
        {
            var a = after[b.Id];
            _out.WriteLine($"  #{a.Id} {a.Name} [{a.Platform}] chơi {a.PlayCount} lần → {Path.GetFileName(a.LaunchFile)}");
            Assert.NotEqual(ScanStatus.Missing, a.ScanStatus);
            if (b.Platform != GameDatabase.UnknownPlatform) Assert.Equal(b.Platform, a.Platform);
            Assert.Equal(b.Launch, a.LaunchFile);                 // file chạy không đổi → tên save không đổi
            Assert.Equal(b.Fav, a.IsFavorite);
            Assert.Equal(b.Plays, a.PlayCount);
            Assert.Equal(b.Last, a.LastPlayedAt);
        }
        foreach (var added in after.Values.Where(a => before.All(b => b.Id != a.Id)))
            _out.WriteLine($"  + mới nhận ra: {added.Name} [{added.Platform}] {added.ScanMessage}");

        // 4. Chuẩn bị chơi từng game (nhận lại save tên cũ, sao lưu): không mất nội dung save nào
        var guard = new SaveGuard(paths);
        var all = db.GetGames(includeMissing: true);
        var playable = db.GetGames().Where(g => g.Platform != GameDatabase.UnknownPlatform).ToList();
        var locs = playable.ToDictionary(g => g.Id, g => guard.Locate(g, all, env.Catalog));
        foreach (var g in playable) guard.PrepareForLaunch(db, g, locs[g.Id]);
        var backups = Directory.Exists(guard.AutoBackupsDir)
            ? Directory.EnumerateFiles(guard.AutoBackupsDir, "*", SearchOption.AllDirectories).Select(Hash).ToHashSet()
            : new HashSet<string>();
        foreach (var (file, hash) in saves)
        {
            bool same = File.Exists(file) && Hash(file) == hash;
            if (!same) _out.WriteLine($"  ~ đã thay (bản cũ trong sao lưu: {backups.Contains(hash)}): {Path.GetRelativePath(copy, file)}");
            Assert.True(same || backups.Contains(hash), $"Mất nội dung save: {file}");
        }
        foreach (var f in saveDirs.SelectMany(d => Directory.EnumerateFiles(d, "*", SearchOption.AllDirectories)).Where(f => !saves.ContainsKey(f)))
            _out.WriteLine($"  + nhận lại: {Path.GetRelativePath(copy, f)}");

        // 5. Chạy thật bằng RetroArch (nếu có): mỗi game có save nạp đúng file save, save còn nguyên
        if (AppDir() == null || !File.Exists(paths.RetroArchExe)) { _out.WriteLine("Không chạy RetroArch: chưa đặt GAMECENTER_E2E_APPDIR"); return; }
        RetroArchConfig.Write(paths, Settings);
        var launcher = new EmulatorLauncher(paths, env.Catalog, Settings);
        foreach (var g in playable.Take(6))
        {
            var loc = locs[g.Id];
            var srm = guard.FindSaveFiles(loc.ContentName, loc.SavesDir).FirstOrDefault(f => Path.GetExtension(f) == ".srm");
            if (srm == null) continue;
            var plan = launcher.Plan(g);
            Assert.Equal(LaunchProblem.None, plan.Problem);
            var cfgs = new List<string>();
            if (SaveGuard.AppendConfig(loc) is { } perGame)
            {
                cfgs.Add(Path.Combine(paths.ConfigDir, "save-dir.cfg"));
                File.WriteAllText(cfgs[^1], perGame);
            }
            bool hasState = new SaveStateService(loc.StatesDir).FindAutoState(g.LaunchFile) != null;
            if (hasState)
            {
                cfgs.Add(Path.Combine(paths.ConfigDir, "resume.cfg"));
                File.WriteAllText(cfgs[^1], "savestate_auto_load = \"true\"\n");
            }
            EmulatorLauncher.AddAppendConfigs(plan.StartInfo!, cfgs);
            var srmHash = Hash(srm);
            var log = Launch(paths, plan.StartInfo!, "savestate_auto_save = \"false\"\n");
            Assert.Contains(srm, log);                              // RetroArch nạp đúng file save
            Assert.Equal(srmHash, Hash(srm));                        // save còn nguyên sau khi thoát
            if (hasState) Assert.Matches(@"\[State\][^\n]*(state\.auto)", log);
            _out.WriteLine($"  ▶ {g.Name}: nạp {Path.GetFileName(srm)}{(hasState ? " + chỗ đang chơi" : "")}, save giữ nguyên");
        }
    }

    /// <summary>
    /// Game thùng với core FinalBurn Neo thật: RetroArch đưa nguyên file zip cho core (không giải nén), và FBNeo tìm
    /// BIOS / bộ gốc ở đúng các chỗ Game Center kiểm tra trước khi chạy (cạnh file game, BIOS/fbneo, BIOS).
    /// Không có ROM thật nên dùng ROM giả: FBNeo vẫn mở game và báo thiếu ROM trên màn hình, đủ để xem nó tìm file ở đâu.
    /// </summary>
    [Fact]
    public void E2E_Arcade_FbneoGetsZip_AndSearchesWhereGameCenterChecks()
    {
        if (AppDir() is not { } appDir) { _out.WriteLine("Bỏ qua: chưa đặt GAMECENTER_E2E_APPDIR"); return; }
        using var env = new TestEnv();
        var paths = new AppPaths(appDir, env.Root);
        paths.EnsureDataFolders();
        var core = paths.CorePath("fbneo_libretro.dll");
        if (!File.Exists(core)) { _out.WriteLine("Bỏ qua: chưa có core FBNeo"); return; }

        static void Zip(string path, params string[] entries)
        {
            using var z = System.IO.Compression.ZipFile.Open(path, System.IO.Compression.ZipArchiveMode.Create);
            foreach (var entry in entries)
            {
                using var s = z.CreateEntry(entry).Open();
                s.Write(Encoding.ASCII.GetBytes("ROM GIA " + entry));
            }
        }
        // kof97pls: bản phụ của kof97 (bộ gốc để cạnh), cần BIOS neogeo (để trong thư mục BIOS)
        var game = Path.GetFullPath(env.File("Arcade/kof97pls.zip"));
        File.Delete(game);
        Zip(game, "kf97-p1p.bin", "kf97-p2p.bin", "kf97-s1p.bin");
        Zip(Path.Combine(Path.GetDirectoryName(game)!, "kof97.zip"), "232-p1.p1", "232-m1.m1");
        Zip(Path.Combine(paths.BiosDir, "neogeo.zip"), "sfix.sfix", "sm1.sm1");

        var scanner = new GameScanner(env.Catalog, paths.GamesDir, paths.PlaylistsDir, paths.BiosDir);
        var db = new GameDatabase(paths.DatabaseFile);
        db.Initialize(env.Catalog);
        db.ApplyScan(scanner.Scan());
        var record = db.GetGames().Single(g => g.SourceFile == game);
        Assert.Equal("Arcade", record.Platform);
        Assert.Equal("The King of Fighters '97 Plus (bootleg)", record.Title);

        // ROM giả: Game Center báo trước (ROM khác phiên bản → hỏi "Vẫn chơi"), không chặn
        var launcher = new EmulatorLauncher(paths, env.Catalog, Settings);
        var plan = launcher.Plan(record);
        Assert.Equal(LaunchProblem.None, plan.Problem);
        Assert.NotNull(plan.Warning);
        Assert.Equal(game, plan.StartInfo!.ArgumentList[^1]);

        var log = Launch(paths, plan.StartInfo);
        foreach (var line in log.Split('\n').Where(l => l.Contains("[FBNeo]")).Take(40))
            _out.WriteLine("  FBNeo | " + line.TrimEnd());
        // Core nhận đúng file zip (RetroArch không giải nén ra thư mục tạm)
        Assert.Contains("Romset found at " + Path.Combine(Path.GetDirectoryName(game)!, "kof97pls"), log);
        // Bộ gốc cạnh file game, BIOS trong thư mục BIOS: đúng như Game Center tìm
        Assert.Contains("Romset found at " + Path.Combine(Path.GetDirectoryName(game)!, "kof97"), log);
        Assert.Contains("Romset found at " + Path.Combine(paths.BiosDir, "neogeo"), log);
    }
}
