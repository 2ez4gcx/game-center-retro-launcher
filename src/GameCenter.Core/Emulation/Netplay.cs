using System.Diagnostics;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace GameCenter.Core.Emulation;

/// <summary>Một phòng chơi qua mạng trong danh sách phòng công khai của RetroArch (lobby.libretro.com).</summary>
/// <param name="Host">Địa chỉ để nối vào: máy chủ trung chuyển nếu phòng dùng trung chuyển, không thì máy chủ phòng.</param>
/// <param name="MitmSession">Mã phiên trên máy chủ trung chuyển; null nếu nối thẳng.</param>
public sealed record LobbyRoom(long Id, string Username, string GameName, string CoreName, string Host, int Port,
    string? MitmSession, bool HasPassword, int PlayerCount);

/// <summary>
/// Chơi cùng bạn qua mạng (docs/choi-qua-mang.md).
/// <list type="bullet">
/// <item>Hệ máy nhẹ (NES, SNES, Mega Drive, PS1, game thùng...): netplay của RetroArch. Người tạo phòng mở game với
/// "-H" qua máy chủ trung chuyển của libretro (không phải mở cổng modem), phòng hiện trong danh sách phòng công khai với
/// tên "GC-&lt;mã phòng&gt;" và có mật khẩu. Người vào phòng nhập mã phòng trong Game Center; Game Center tìm phòng trong
/// danh sách rồi mở RetroArch với "-C &lt;máy chủ trung chuyển&gt; --mitm-session &lt;phiên&gt;". RetroArch luôn tự hỏi
/// mật khẩu trên màn hình (không đọc từ cấu hình), nên người vào phòng gõ mật khẩu ở đó.</item>
/// <item>PSP: chế độ chơi chung "Ad Hoc" của chính game, qua máy chủ ad-hoc công cộng của PPSSPP (socom.cc). Dùng được
/// cả máy tính lẫn Android vì core PPSSPP tự nói chuyện với máy chủ đó.</item>
/// </list>
/// </summary>
public static class Netplay
{
    /// <summary>
    /// Hệ máy chơi được netplay: game có chế độ 2 người trên một máy, core nhẹ và chụp / nạp trạng thái chính xác.
    /// Không có GB / GBA (chơi 2 người cần cáp nối, netplay không thay được), PS2 (quá nặng để chạy lại khung hình).
    /// </summary>
    public static readonly IReadOnlySet<string> Platforms =
        new HashSet<string>(StringComparer.OrdinalIgnoreCase) { "NES", "SNES", "MasterSystem", "MegaDrive", "PS1", "Arcade" };

    public const string AdhocPlatform = "PSP";

    public static bool Supports(string platform) => Platforms.Contains(platform);

    /// <summary>Có mục "Chơi cùng bạn qua mạng": netplay hoặc PSP ad-hoc.</summary>
    public static bool HasOnlinePlay(string platform) => Supports(platform) || IsAdhoc(platform);

    public static bool IsAdhoc(string platform) => platform.Equals(AdhocPlatform, StringComparison.OrdinalIgnoreCase);

    /// <summary>Máy chủ trung chuyển gần Việt Nam nhất trong danh sách của RetroArch (nyc, madrid, saopaulo, singapore).</summary>
    public const string RelayServer = "singapore";

    /// <summary>Danh sách phòng; máy chủ chỉ có http (RetroArch cũng dùng http).</summary>
    public const string LobbyUrl = "http://lobby.libretro.com/list/";

    /// <summary>Tên người tạo phòng trong danh sách phòng: "GC-" + mã phòng.</summary>
    public const string NickPrefix = "GC-";
    public const string GuestNick = "GC-ban";

    /// <summary>Máy chủ ad-hoc PSP mặc định của PPSSPP.</summary>
    public const string AdhocServer = "socom.cc";

    /// <summary>Chữ dùng cho mã: bỏ I, O, 0, 1 để đọc qua điện thoại không nhầm.</summary>
    private const string Alphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    public const int CodeLength = 4;

    public static string NewCode()
    {
        var sb = new StringBuilder(CodeLength);
        for (int i = 0; i < CodeLength; i++) sb.Append(Alphabet[RandomNumberGenerator.GetInt32(Alphabet.Length)]);
        return sb.ToString();
    }

    /// <summary>
    /// Mã phòng người chơi gõ / dán ("k7p2", "K7P2 ", "GC-K7P2"): chữ hoa, bỏ dấu cách và gạch; null nếu không hợp lệ.
    /// Gõ nhầm O / I / 0 / 1 không có trong mã thì cũng không hợp lệ (để báo sớm thay vì tìm không ra phòng).
    /// </summary>
    public static string? NormalizeCode(string? text)
    {
        if (text == null) return null;
        var s = new string(text.Where(char.IsLetterOrDigit).Select(char.ToUpperInvariant).ToArray());
        if (s.Length == CodeLength + 2 && s.StartsWith("GC", StringComparison.Ordinal)) s = s[2..];
        return s.Length == CodeLength && s.All(c => Alphabet.Contains(c)) ? s : null;
    }

    /// <summary>Cấu hình phụ (--appendconfig) cho người tạo phòng.</summary>
    public static string HostConfig(string password) => Cfg(new()
    {
        ["netplay_use_mitm_server"] = "true",
        ["netplay_mitm_server"] = RelayServer,
        // Phải có trong danh sách phòng công khai thì người vào mới tìm được mã phiên trên máy chủ trung chuyển
        ["netplay_public_announce"] = "true",
        ["netplay_nat_traversal"] = "false",
        ["netplay_password"] = password,
        ["netplay_spectate_password"] = "",
        ["netplay_start_as_spectator"] = "false",
        // Chỉ một người bạn vào được (người lạ thấy phòng trong danh sách cũng không chiếm được chỗ khi bạn đã vào)
        ["netplay_max_connections"] = "1",
        ["netplay_max_ping"] = "0",
        ["savestate_auto_save"] = "false",
        ["savestate_auto_load"] = "false",
    });

    /// <summary>Cấu hình phụ cho người vào phòng. Save của người vào phòng RetroArch tự để riêng (thư mục ".netplay").</summary>
    public static string JoinConfig() => Cfg(new()
    {
        ["netplay_start_as_spectator"] = "false",
        ["savestate_auto_save"] = "false",
        ["savestate_auto_load"] = "false",
    });

    private static string Cfg(Dictionary<string, string> keys) =>
        string.Concat(keys.Select(k => $"{k.Key} = \"{k.Value}\"\n"));

    /// <summary>Tham số tạo phòng, chèn trước "-L".</summary>
    public static void AddHostArgs(ProcessStartInfo psi, string code) =>
        InsertBeforeCore(psi, "-H", "--nick", NickPrefix + code);

    /// <summary>Tham số vào phòng, chèn trước "-L".</summary>
    public static void AddJoinArgs(ProcessStartInfo psi, LobbyRoom room)
    {
        var args = new List<string> { "-C", room.Host, "--port", room.Port.ToString() };
        if (!string.IsNullOrEmpty(room.MitmSession)) { args.Add("--mitm-session"); args.Add(room.MitmSession); }
        args.Add("--nick");
        args.Add(GuestNick);
        InsertBeforeCore(psi, args.ToArray());
    }

    private static void InsertBeforeCore(ProcessStartInfo psi, params string[] args)
    {
        int at = psi.ArgumentList.IndexOf("-L");
        if (at < 0) at = psi.ArgumentList.Count;
        for (int i = 0; i < args.Length; i++) psi.ArgumentList.Insert(at + i, args[i]);
    }

    /// <summary>Tìm phòng "GC-&lt;mã&gt;" trong danh sách phòng (JSON của lobby.libretro.com); phòng mới nhất nếu trùng.</summary>
    public static LobbyRoom? FindRoom(string lobbyJson, string code)
    {
        var nick = NickPrefix + code;
        using var doc = JsonDocument.Parse(lobbyJson);
        if (doc.RootElement.ValueKind != JsonValueKind.Array) return null;
        LobbyRoom? best = null;
        string bestUpdated = "";
        foreach (var item in doc.RootElement.EnumerateArray())
        {
            if (!item.TryGetProperty("fields", out var f) || f.ValueKind != JsonValueKind.Object) continue;
            if (!string.Equals(Str(f, "username"), nick, StringComparison.OrdinalIgnoreCase)) continue;
            var mitmIp = Str(f, "mitm_ip");
            bool relay = !string.IsNullOrEmpty(mitmIp) && !string.IsNullOrEmpty(Str(f, "mitm_session"));
            var room = new LobbyRoom(
                Int(f, "id"), Str(f, "username"), Str(f, "game_name"), Str(f, "core_name"),
                relay ? mitmIp : Str(f, "ip"),
                (int)(relay ? Int(f, "mitm_port") : Int(f, "port")),
                relay ? Str(f, "mitm_session") : null,
                f.TryGetProperty("has_password", out var p) && p.ValueKind == JsonValueKind.True,
                (int)Int(f, "player_count"));
            var updated = Str(f, "updated");
            if (best == null || string.CompareOrdinal(updated, bestUpdated) > 0) { best = room; bestUpdated = updated; }
        }
        return best is { Host.Length: > 0, Port: > 0 } ? best : null;
    }

    private static string Str(JsonElement o, string name) =>
        o.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";

    private static long Int(JsonElement o, string name) =>
        o.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.Number && v.TryGetInt64(out var n) ? n : 0;

    private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(20) };

    /// <summary>Tải danh sách phòng và tìm phòng có mã cho trước. Lỗi mạng: ném HttpRequestException / TaskCanceledException.</summary>
    public static async Task<LobbyRoom?> FindRoomAsync(string code, CancellationToken ct = default)
    {
        var json = await Http.GetStringAsync(LobbyUrl, ct);
        return FindRoom(json, code);
    }

    /// <summary>Phòng có đúng game đang chọn không: RetroArch báo tên file game (không có đuôi).</summary>
    public static bool SameGame(LobbyRoom room, string launchFile) =>
        string.Equals(room.GameName.Trim(), Path.GetFileNameWithoutExtension(launchFile).Trim(), StringComparison.OrdinalIgnoreCase);

    /// <summary>
    /// Tùy chọn core PPSSPP: bật mạng (WLAN giả) và dùng máy chủ ad-hoc <see cref="AdhocServer"/>. Tắt khi chơi bình
    /// thường, vì PPSSPP ghi chú bật mạng có thể làm vài game lỗi. Địa chỉ MAC để mặc định (toàn số 0): core tự tạo ngẫu
    /// nhiên, nên hai máy không trùng nhau.
    /// </summary>
    public static IReadOnlyDictionary<string, string> AdhocCoreOptions(bool enabled) => enabled
        ? new Dictionary<string, string>
        {
            ["ppsspp_enable_wlan"] = "enabled",
            ["ppsspp_change_pro_ad_hoc_server_address"] = AdhocServer,
            ["ppsspp_enable_builtin_pro_ad_hoc_server"] = "disabled",
        }
        : new Dictionary<string, string> { ["ppsspp_enable_wlan"] = "disabled" };
}
