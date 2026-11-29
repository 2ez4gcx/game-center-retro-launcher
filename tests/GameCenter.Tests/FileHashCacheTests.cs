using GameCenter.Core.Scanning;

namespace GameCenter.Tests;

/// <summary>Quét lại không đọc lại file game chưa đổi (đỡ tốn pin trên Android), nhưng file đổi thì phải tính lại.</summary>
public class FileHashCacheTests
{
    [Fact]
    public void Rescan_ReusesHashOfUnchangedFile_RecomputesChangedFile_AndSurvivesRestart()
    {
        using var env = new TestEnv();
        var rom = env.File("GBA/game.gba", new byte[] { 1, 2, 3, 4 });
        var cacheFile = Path.Combine(env.Paths.DatabaseDir, "file-hashes.txt");
        int reads = 0;
        string? Compute(FileInfo f) { reads++; return Convert.ToHexString(File.ReadAllBytes(f.FullName)); }

        var cache = new FileHashCache(cacheFile);
        Assert.Equal("01020304", cache.Get(new FileInfo(rom), Compute));
        Assert.Equal("01020304", cache.Get(new FileInfo(rom), Compute));
        Assert.Equal(1, reads);
        cache.Save(prune: true);

        // Mở lại app: vẫn nhớ
        var reopened = new FileHashCache(cacheFile);
        Assert.Equal("01020304", reopened.Get(new FileInfo(rom), Compute));
        Assert.Equal(1, reads);

        // File đổi nội dung (dung lượng khác): tính lại
        File.WriteAllBytes(rom, new byte[] { 9, 9, 9, 9, 9 });
        Assert.Equal("0909090909", reopened.Get(new FileInfo(rom), Compute));
        Assert.Equal(2, reads);
    }

    [Fact]
    public void Save_WithPrune_ForgetsFilesNotSeenInLastScan()
    {
        using var env = new TestEnv();
        var a = env.File("NES/a.nes", new byte[] { 1 });
        var b = env.File("NES/b.nes", new byte[] { 2 });
        var cacheFile = Path.Combine(env.Paths.DatabaseDir, "file-hashes.txt");
        var cache = new FileHashCache(cacheFile);
        cache.Get(new FileInfo(a), _ => "A");
        cache.Get(new FileInfo(b), _ => "B");
        cache.Save(prune: true);
        Assert.Equal(2, new FileHashCache(cacheFile).Count);

        // Lần quét sau chỉ còn a
        cache.Get(new FileInfo(a), _ => "A");
        cache.Save(prune: true);
        Assert.Equal(1, new FileHashCache(cacheFile).Count);
    }

    [Fact]
    public void Scanner_WithCache_GivesSameHashAsWithout()
    {
        using var env = new TestEnv();
        env.File("GBA/game.gba", Enumerable.Range(0, 4096).Select(i => (byte)i).ToArray());
        var plain = Assert.Single(env.Scan()).FileHash;
        var cache = new FileHashCache();
        var scanner = new GameScanner(env.Catalog, env.Paths.GamesDir, env.Paths.PlaylistsDir) { Hashes = cache };
        Assert.Equal(plain, Assert.Single(scanner.Scan()).FileHash);
        Assert.Equal(1, cache.Count);
        Assert.Equal(plain, Assert.Single(scanner.Scan()).FileHash);
    }
}
