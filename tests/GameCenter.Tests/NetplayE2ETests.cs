using System.Diagnostics;
using GameCenter.Core.Config;
using GameCenter.Core.Data;
using GameCenter.Core.Emulation;
using Xunit.Abstractions;

namespace GameCenter.Tests;

/// <summary>
/// Chơi qua mạng thật: hai RetroArch trên cùng máy, một bên tạo phòng qua máy chủ trung chuyển của libretro, bên kia tìm
/// phòng trong danh sách phòng công khai rồi vào bằng mã phiên, đúng các lệnh Game Center tạo (<see cref="Netplay"/>).
/// Cần internet và hiện 2 cửa sổ khoảng một phút, nên chỉ chạy khi đặt cả hai biến:
///   $env:GAMECENTER_E2E_APPDIR = "C:\GameCenter"; $env:GAMECENTER_E2E_NETPLAY = "1"; dotnet test --filter Netplay_E2E
/// Phòng thử không đặt mật khẩu (RetroArch bắt người vào phòng tự gõ mật khẩu trên màn hình), game là ROM Game Boy giả.
/// Phòng thử hiện trong danh sách phòng công khai trong lúc chạy, với tên "GC-xxxx" và game "gc-netplay-test".
/// </summary>
public class NetplayE2ETests
{
    private readonly ITestOutputHelper _out;
    public NetplayE2ETests(ITestOutputHelper output) => _out = output;

    private static byte[] GbRom()
    {
        var b = new byte[0x8000];
        new byte[] { 0xCE, 0xED, 0x66, 0x66, 0xCC, 0x0D, 0x00, 0x0B }.CopyTo(b, 0x104);
        "NETTEST "u8.ToArray().CopyTo(b, 0x134);
        byte x = 0;
        for (int i = 0x134; i <= 0x14C; i++) x = (byte)(x - b[i] - 1);
        b[0x14D] = x;
        return b;
    }

    /// <summary>Dòng "[Netplay]" trong log RetroArch (đọc được trong lúc RetroArch còn ghi).</summary>
    private static List<string> NetplayLines(string log)
    {
        if (!File.Exists(log)) return new();
        using var fs = new FileStream(log, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        using var reader = new StreamReader(fs);
        return reader.ReadToEnd().Split('\n').Where(l => l.Contains("[Netplay]")).ToList();
    }

    [Fact]
    public async Task Netplay_E2E_HostThroughRelay_FriendJoinsWithCode()
    {
        var appDir = Environment.GetEnvironmentVariable("GAMECENTER_E2E_APPDIR");
        if (string.IsNullOrWhiteSpace(appDir) || !Directory.Exists(Path.Combine(appDir, "Emulators"))
            || Environment.GetEnvironmentVariable("GAMECENTER_E2E_NETPLAY") != "1")
        {
            _out.WriteLine("Bỏ qua: cần GAMECENTER_E2E_APPDIR và GAMECENTER_E2E_NETPLAY=1");
            return;
        }

        using var hostEnv = new TestEnv();
        using var guestEnv = new TestEnv();
        var settings = new AppSettings { Fullscreen = false };
        var processes = new List<Process>();
        var logs = new List<string>();

        ProcessStartInfo Prepare(TestEnv env, out AppPaths paths)
        {
            paths = new AppPaths(appDir, env.Root);
            paths.EnsureDataFolders();
            var rom = env.File("GB/gc-netplay-test.gb", GbRom());
            RetroArchConfig.Write(paths, settings);
            var game = new GameRecord { Id = 1, Platform = "GB", LaunchFile = rom, SourceFile = rom, Title = "Netplay test" };
            var plan = new EmulatorLauncher(paths, env.Catalog, settings).Plan(game);
            Assert.Equal(LaunchProblem.None, plan.Problem);
            var psi = plan.StartInfo!;
            psi.ArgumentList.Insert(0, "--max-frames=7200");
            psi.ArgumentList.Insert(1, "--verbose");
            psi.ArgumentList.Insert(2, "--log-file");
            psi.ArgumentList.Insert(3, Path.Combine(paths.LogsDir, "retroarch.log"));
            logs.Add(Path.Combine(paths.LogsDir, "retroarch.log"));
            return psi;
        }

        Process Start(ProcessStartInfo psi, AppPaths paths, string cfg)
        {
            var extra = Path.Combine(paths.ConfigDir, "e2e-netplay.cfg");
            File.WriteAllText(extra, cfg + "audio_enable = \"false\"\nvideo_window_save_positions = \"false\"\n");
            EmulatorLauncher.AddAppendConfigs(psi, new[] { extra });
            _out.WriteLine("RUN " + string.Join(" ", psi.ArgumentList.Select(a => $"\"{a}\"")));
            var p = Process.Start(psi)!;
            processes.Add(p);
            return p;
        }

        try
        {
            var code = Netplay.NewCode();
            var hostPsi = Prepare(hostEnv, out var hostPaths);
            Netplay.AddHostArgs(hostPsi, code);
            Start(hostPsi, hostPaths, Netplay.HostConfig(""));

            // Phòng hiện trong danh sách sau vài giây
            LobbyRoom? room = null;
            for (int i = 0; i < 30 && room == null; i++)
            {
                await Task.Delay(3000);
                room = await Netplay.FindRoomAsync(code);
            }
            Assert.NotNull(room);
            _out.WriteLine($"Phòng {room!.Username}: {room.GameName}, {room.CoreName}, qua {room.Host}:{room.Port}, phiên {room.MitmSession}");
            Assert.False(string.IsNullOrEmpty(room.MitmSession), "Phòng không qua máy chủ trung chuyển");
            Assert.Equal(1, room.PlayerCount);

            var guestPsi = Prepare(guestEnv, out var guestPaths);
            Netplay.AddJoinArgs(guestPsi, room);
            Start(guestPsi, guestPaths, Netplay.JoinConfig());

            // Người vào phòng nối được: log phòng ghi nhận kết nối từ "GC-ban", log khách ghi đã nối tới "GC-<mã>"
            // (danh sách phòng công khai cập nhật số người chơi chậm, có khi hơn một phút, nên không dựa vào đó).
            // Log của RetroArch theo ngôn ngữ Game Center nên chỉ dò tên người chơi.
            bool joined = false;
            for (int i = 0; i < 20 && !joined; i++)
            {
                await Task.Delay(3000);
                joined = NetplayLines(logs[0]).Any(l => l.Contains($"\"{Netplay.GuestNick}\""))
                         && NetplayLines(logs[1]).Any(l => l.Contains($"\"{Netplay.NickPrefix}{code}\""));
            }
            Assert.True(joined, "Người vào phòng không nối được tới phòng");
        }
        finally
        {
            foreach (var p in processes)
            {
                try { if (!p.HasExited) p.Kill(); p.WaitForExit(10_000); } catch (InvalidOperationException) { }
                p.Dispose();
            }
            // Dòng netplay trong log hai bên, để biết vì sao không nối được
            for (int i = 0; i < logs.Count; i++)
                if (File.Exists(logs[i]))
                    foreach (var line in NetplayLines(logs[i]))
                        _out.WriteLine($"  {(i == 0 ? "phòng" : "khách")} | {line}");
        }
    }
}
