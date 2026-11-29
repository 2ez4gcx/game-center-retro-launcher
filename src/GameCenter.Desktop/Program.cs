using Avalonia;
using Avalonia.Media;
using Avalonia.Media.Fonts;

namespace GameCenter.Desktop;

internal static class Program
{
    [STAThread]
    public static void Main(string[] args) =>
        BuildAvaloniaApp().StartWithClassicDesktopLifetime(args);

    public static AppBuilder BuildAvaloniaApp() =>
        AppBuilder.Configure<App>()
            .UsePlatformDetect()
            // Font đóng sẵn trong app (assets/fonts, Google Fonts, giấy phép OFL) để chữ tiếng Việt có dấu đẹp và mọi máy
            // trông giống nhau: Be Vietnam Pro cho chữ thường, Chakra Petch cho tiêu đề (TechFont trong App.axaml)
            .ConfigureFonts(fonts => fonts.AddFontCollection(new EmbeddedFontCollection(
                new Uri("fonts:GameCenter", UriKind.Absolute), new Uri("avares://GameCenter/Assets/Fonts", UriKind.Absolute))))
            .With(new FontManagerOptions { DefaultFamilyName = "fonts:GameCenter#Be Vietnam Pro" })
            .LogToTrace();
}
