namespace QuietMusic;

internal static class BrowserPolicy
{
    public const string StartUrl = "https://music.apple.com/cn/search";

    public static bool IsMusicPage(string? url) =>
        Uri.TryCreate(url, UriKind.Absolute, out var uri) &&
        uri.Scheme == Uri.UriSchemeHttps && uri.IdnHost == "music.apple.com" &&
        uri.IsDefaultPort && uri.UserInfo.Length == 0;

    public static string FindEdge()
    {
        var candidates = new[]
        {
            Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),
            Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData)
        };
        foreach (var root in candidates)
        {
            var path = Path.Combine(root, "Microsoft", "Edge", "Application", "msedge.exe");
            if (File.Exists(path)) return path;
        }
        throw new FileNotFoundException("未找到 Microsoft Edge。请安装或更新 Edge 后重新打开 Quiet Music。\nhttps://www.microsoft.com/edge");
    }

    public static Uri ParseEndpoint(string[] lines)
    {
        if (lines.Length < 2 || !int.TryParse(lines[0], out var port) || port is < 1 or > 65535 ||
            !lines[1].StartsWith("/devtools/browser/", StringComparison.Ordinal) ||
            lines[1].Any(c => !(char.IsAsciiLetterOrDigit(c) || c is '/' or '-')))
            throw new IOException("Edge 尚未生成有效的本地连接地址。");
        return new Uri($"ws://127.0.0.1:{port}{lines[1]}");
    }
}
