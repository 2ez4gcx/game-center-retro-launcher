using System.Diagnostics;
using GameCenter.Core.Config;
using GameCenter.Core.Emulation;

namespace GameCenter.Tests;

/// <summary>Chơi cùng bạn qua mạng (Netplay): mã phòng, tìm phòng trong danh sách, tham số RetroArch, PSP ad-hoc.</summary>
public class NetplayTests
{
    [Fact]
    public void NewCode_ReadableAndAcceptedBack()
    {
        for (int i = 0; i < 200; i++)
        {
            var code = Netplay.NewCode();
            Assert.Equal(Netplay.CodeLength, code.Length);
            Assert.DoesNotContain(code, c => c is 'I' or 'O' or '0' or '1');
            Assert.Equal(code, Netplay.NormalizeCode(code));
        }
    }

    [Theory]
    [InlineData("k7p2", "K7P2")]
    [InlineData(" K7-P2 ", "K7P2")]
    [InlineData("GC-K7P2", "K7P2")]
    [InlineData("gc k7p2", "K7P2")]
    [InlineData("K7P", null)]
    [InlineData("K7P2X", null)]
    [InlineData("K0P2", null)]   // số 0 không có trong mã
    [InlineData("", null)]
    [InlineData(null, null)]
    public void NormalizeCode(string? text, string? expected) => Assert.Equal(expected, Netplay.NormalizeCode(text));

    // Mẫu rút gọn từ http://lobby.libretro.com/list/ (phòng qua máy chủ trung chuyển và phòng nối thẳng)
    private const string Lobby = """
        [
          {"fields": {"id": 10, "username": "Someone", "game_name": "dino", "core_name": "FinalBurn Neo",
                      "ip": "203.0.113.5", "port": 55435, "mitm_ip": "", "mitm_port": 0, "mitm_session": "",
                      "has_password": false, "player_count": 1, "updated": "2026-11-30T08:00:00Z"}},
          {"fields": {"id": 11, "username": "GC-K7P2", "game_name": "Contra (USA)", "core_name": "FCEUmm",
                      "ip": "198.51.100.7", "port": 55435, "mitm_ip": "asia-southeast1.relay.retroarch.com",
                      "mitm_port": 55435, "mitm_session": "zFJyCIklhFHiHIjp", "has_password": true,
                      "player_count": 1, "updated": "2026-11-30T08:39:03Z"}},
          {"fields": {"id": 12, "username": "GC-ABCD", "game_name": "Streets", "core_name": "Genesis Plus GX",
                      "ip": "198.51.100.8", "port": 55435, "mitm_ip": "", "mitm_port": 0, "mitm_session": "",
                      "has_password": true, "player_count": 1, "updated": "2026-11-30T08:10:00Z"}}
        ]
        """;

    [Fact]
    public void FindRoom_RelayRoom_UsesRelayAndSession()
    {
        var room = Netplay.FindRoom(Lobby, "K7P2");
        Assert.NotNull(room);
        Assert.Equal("asia-southeast1.relay.retroarch.com", room!.Host);
        Assert.Equal(55435, room.Port);
        Assert.Equal("zFJyCIklhFHiHIjp", room.MitmSession);
        Assert.True(room.HasPassword);
        Assert.Equal("Contra (USA)", room.GameName);
    }

    [Fact]
    public void FindRoom_DirectRoom_UsesHostIp()
    {
        var room = Netplay.FindRoom(Lobby, "ABCD")!;
        Assert.Equal("198.51.100.8", room.Host);
        Assert.Null(room.MitmSession);
    }

    [Fact]
    public void FindRoom_MissingOrBadList_ReturnsNull()
    {
        Assert.Null(Netplay.FindRoom(Lobby, "ZZZZ"));
        Assert.Null(Netplay.FindRoom("{}", "K7P2"));
        Assert.Null(Netplay.FindRoom("[]", "K7P2"));
    }

    [Fact]
    public void FindRoom_SameCodeTwice_TakesNewest()
    {
        const string json = """
            [{"fields": {"username": "GC-K7P2", "game_name": "old", "ip": "198.51.100.1", "port": 55435, "updated": "2026-11-30T07:00:00Z"}},
             {"fields": {"username": "GC-K7P2", "game_name": "new", "ip": "198.51.100.2", "port": 55435, "updated": "2026-11-30T09:00:00Z"}}]
            """;
        Assert.Equal("new", Netplay.FindRoom(json, "K7P2")!.GameName);
    }

    private static ProcessStartInfo RetroArch()
    {
        var psi = new ProcessStartInfo("retroarch.exe");
        foreach (var a in new[] { "--config", "ra.cfg", "-L", "core.dll", "game.nes" }) psi.ArgumentList.Add(a);
        return psi;
    }

    [Fact]
    public void HostArgs_BeforeCoreAndContent()
    {
        var psi = RetroArch();
        Netplay.AddHostArgs(psi, "K7P2");
        Assert.Equal(new[] { "--config", "ra.cfg", "-H", "--nick", "GC-K7P2", "-L", "core.dll", "game.nes" }, psi.ArgumentList);
    }

    [Fact]
    public void JoinArgs_RelayRoom_PassesSession()
    {
        var psi = RetroArch();
        Netplay.AddJoinArgs(psi, Netplay.FindRoom(Lobby, "K7P2")!);
        Assert.Equal(new[] { "--config", "ra.cfg", "-C", "asia-southeast1.relay.retroarch.com", "--port", "55435",
            "--mitm-session", "zFJyCIklhFHiHIjp", "--nick", Netplay.GuestNick, "-L", "core.dll", "game.nes" }, psi.ArgumentList);
        // --appendconfig chèn sau vẫn đứng trước -L
        EmulatorLauncher.AddAppendConfigs(psi, new[] { "netplay.cfg" });
        Assert.True(psi.ArgumentList.IndexOf("--appendconfig") < psi.ArgumentList.IndexOf("-L"));
    }

    [Fact]
    public void HostConfig_RelayPasswordOneFriendNoStates()
    {
        var cfg = RetroArchConfig.Parse(Netplay.HostConfig("9QXM").Split('\n')).ToDictionary(k => k.Key, k => k.Value);
        Assert.Equal("true", cfg["netplay_use_mitm_server"]);
        Assert.Equal(Netplay.RelayServer, cfg["netplay_mitm_server"]);
        Assert.Equal("true", cfg["netplay_public_announce"]);
        Assert.Equal("9QXM", cfg["netplay_password"]);
        Assert.Equal("1", cfg["netplay_max_connections"]);
        Assert.Equal("false", cfg["savestate_auto_load"]);
        Assert.Equal("false", cfg["savestate_auto_save"]);
    }

    [Theory]
    [InlineData("NES", true, true)]
    [InlineData("Arcade", true, true)]
    [InlineData("PS1", true, true)]
    [InlineData("PSP", false, true)]
    [InlineData("PS2", false, false)]
    [InlineData("GBA", false, false)]
    public void Platforms(string platform, bool netplay, bool online)
    {
        Assert.Equal(netplay, Netplay.Supports(platform));
        Assert.Equal(online, Netplay.HasOnlinePlay(platform));
    }

    [Fact]
    public void SameGame_ComparesFileNameWithoutExtension()
    {
        var room = Netplay.FindRoom(Lobby, "K7P2")!;
        Assert.True(Netplay.SameGame(room, Path.Combine("Games", "NES", "contra (usa).nes")));
        Assert.False(Netplay.SameGame(room, Path.Combine("Games", "NES", "Contra (Japan).nes")));
    }

    /// <summary>PSP ad-hoc chỉ bật cho lần chạy chơi qua mạng; lần ghi cấu hình sau (chơi bình thường) tự tắt.</summary>
    [Fact]
    public void PspAdhoc_OnlyForThatLaunch()
    {
        using var env = new TestEnv();
        var paths = env.Paths;
        string Option(string key) => RetroArchConfig.Parse(File.ReadAllLines(paths.CoreOptionsCfg)).Last(x => x.Key == key).Value;

        RetroArchConfig.Write(paths, new AppSettings(), false, pspAdhoc: true);
        Assert.Equal("enabled", Option("ppsspp_enable_wlan"));
        Assert.Equal(Netplay.AdhocServer, Option("ppsspp_change_pro_ad_hoc_server_address"));

        RetroArchConfig.Write(paths, new AppSettings(), false);
        Assert.Equal("disabled", Option("ppsspp_enable_wlan"));
    }
}
