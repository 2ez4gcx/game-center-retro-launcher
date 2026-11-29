using System.Collections.Concurrent;
using System.Globalization;
using System.Text;
using GameCenter.Core.Util;

namespace GameCenter.Core.Scanning;

/// <summary>
/// Nhớ mã CRC32 của file game theo (đường dẫn, dung lượng, thời điểm sửa) để lần quét sau không phải đọc lại cả file.
/// Không có bộ nhớ này thì mỗi lần quét (Android: mỗi lần quay lại app, kể cả sau khi chơi xong một game) đọc lại toàn
/// bộ ROM tới 64 MB một file: thư viện vài trăm game là vài GB đọc đĩa, tốn pin và làm máy nóng.
/// File đổi nội dung thì dung lượng hoặc thời điểm sửa đổi theo, nên mã cũ tự bị bỏ.
/// Lưu ra một file văn bản (mỗi dòng: dung lượng, thời điểm, mã, đường dẫn), hỏng hay mất thì chỉ là quét chậm một lần.
/// </summary>
public sealed class FileHashCache
{
    private readonly string? _file;
    private readonly ConcurrentDictionary<string, (long Size, long Ticks, string Hash)> _items = new(StringComparer.Ordinal);
    private readonly ConcurrentDictionary<string, byte> _used = new(StringComparer.Ordinal);
    private bool _dirty;

    public FileHashCache(string? file = null)
    {
        _file = file;
        if (file == null || !File.Exists(file)) return;
        try
        {
            foreach (var line in File.ReadLines(file, Encoding.UTF8))
            {
                var p = line.Split('\t', 4);
                if (p.Length == 4 && long.TryParse(p[0], NumberStyles.None, CultureInfo.InvariantCulture, out var size)
                    && long.TryParse(p[1], NumberStyles.None, CultureInfo.InvariantCulture, out var ticks))
                    _items[p[3]] = (size, ticks, p[2]);
            }
        }
        catch (Exception ex) { Log.Warn($"Bỏ qua bộ nhớ mã file game hỏng: {ex.Message}"); _items.Clear(); }
    }

    public int Count => _items.Count;
    public string? FilePath => _file;

    /// <summary>Mã của file: lấy từ bộ nhớ nếu file chưa đổi, không thì tính bằng <paramref name="compute"/> rồi nhớ lại.</summary>
    public string? Get(FileInfo file, Func<FileInfo, string?> compute)
    {
        long ticks = file.LastWriteTimeUtc.Ticks;
        _used[file.FullName] = 0;
        if (_items.TryGetValue(file.FullName, out var c) && c.Size == file.Length && c.Ticks == ticks) return c.Hash;
        var hash = compute(file);
        if (hash != null)
        {
            _items[file.FullName] = (file.Length, ticks, hash);
            _dirty = true;
        }
        return hash;
    }

    /// <summary>
    /// Ghi ra file (chỉ khi có thay đổi). <paramref name="prune"/>: bỏ mã của các file không được hỏi tới kể từ lần
    /// gọi trước (file game đã xóa / đổi tên), dùng sau một lần quét trọn thư mục game.
    /// </summary>
    public void Save(bool prune = false)
    {
        if (prune)
        {
            foreach (var key in _items.Keys)
                if (!_used.ContainsKey(key) && _items.TryRemove(key, out _)) _dirty = true;
            _used.Clear();
        }
        if (_file == null || !_dirty) return;
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_file)!);
            var sb = new StringBuilder();
            foreach (var (path, v) in _items)
                if (!path.Contains('\n'))
                    sb.Append(v.Size.ToString(CultureInfo.InvariantCulture)).Append('\t')
                      .Append(v.Ticks.ToString(CultureInfo.InvariantCulture)).Append('\t')
                      .Append(v.Hash).Append('\t').Append(path).Append('\n');
            var tmp = _file + ".tmp";
            File.WriteAllText(tmp, sb.ToString(), new UTF8Encoding(false));
            File.Move(tmp, _file, overwrite: true);
            _dirty = false;
        }
        catch (Exception ex) { Log.Warn($"Không ghi được bộ nhớ mã file game: {ex.Message}"); }
    }
}
