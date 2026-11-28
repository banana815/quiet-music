using System.Diagnostics;
using System.Reflection;

namespace QuietMusic;

internal static class Program
{
    private static readonly string DataDirectory = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "QuietMusic");

    [STAThread]
    private static void Main()
    {
        ApplicationConfiguration.Initialize();
        using var mutex = new Mutex(true, @"Local\QuietMusic.Launcher", out var firstInstance);
        using var activate = new EventWaitHandle(false, EventResetMode.AutoReset, @"Local\QuietMusic.Activate");
        if (!firstInstance) { activate.Set(); return; }
        try { RunAsync(activate).GetAwaiter().GetResult(); }
        catch (Exception exception)
        {
            // Do not write cookies, tokens, URLs or page content to logs.
            MessageBox.Show($"无法启动精简播放器。\n\n{exception.Message}\n\n请关闭 Quiet Music 窗口并重试。",
                "Quiet Music", MessageBoxButtons.OK, MessageBoxIcon.Warning);
        }
        finally { mutex.ReleaseMutex(); }
    }

    private static async Task RunAsync(EventWaitHandle activate)
    {
        var profile = Path.Combine(DataDirectory, "EdgeProfile");
        Directory.CreateDirectory(profile);
        var portFile = Path.Combine(profile, "DevToolsActivePort");
        // Edge's normal profile is never opened or copied. Reuse only our own profile.
        await using var cdp = new CdpConnection();
        var connected = false;
        if (File.Exists(portFile))
        {
            // A previous launcher may have stopped while its app window remains open.
            try
            {
                await cdp.ConnectAsync(BrowserPolicy.ParseEndpoint(await File.ReadAllLinesAsync(portFile)));
                connected = true;
            }
            catch { /* A stale endpoint is handled by a fresh launch below. */ }
        }
        if (!connected)
        {
            // A ClientWebSocket cannot reconnect after failure; use a fresh connection.
            await LaunchAndRunAsync(profile, portFile, activate);
            return;
        }
        await RunPlayerAsync(cdp, activate, ensurePage: true);
    }

    private static async Task LaunchAndRunAsync(string profile, string portFile, EventWaitHandle activate)
    {
        if (File.Exists(portFile)) File.Delete(portFile);
        var start = new ProcessStartInfo(BrowserPolicy.FindEdge()) { UseShellExecute = false };
        foreach (var argument in new[]
        {
            $"--user-data-dir={profile}", "--remote-debugging-port=0", "--remote-debugging-address=127.0.0.1",
            "--no-first-run", "--no-default-browser-check", "--disable-background-mode",
            "--window-size=1000,740", $"--app={BrowserPolicy.StartUrl}"
        }) start.ArgumentList.Add(argument);
        using var process = Process.Start(start) ?? throw new IOException("无法启动 Microsoft Edge。");
        var deadline = DateTime.UtcNow.AddSeconds(30);
        Uri? endpoint = null;
        while (DateTime.UtcNow < deadline)
        {
            try
            {
                if (File.Exists(portFile)) endpoint = BrowserPolicy.ParseEndpoint(await File.ReadAllLinesAsync(portFile));
                if (endpoint is not null) break;
            }
            catch (IOException) { }
            await Task.Delay(250);
        }
        if (endpoint is null) throw new IOException("无法连接 Edge。请确认 Edge 已更新，且设备策略允许本地远程调试。");
        await using var cdp = new CdpConnection();
        await cdp.ConnectAsync(endpoint);
        await RunPlayerAsync(cdp, activate, ensurePage: false);
    }

    private static async Task RunPlayerAsync(CdpConnection cdp, EventWaitHandle activate, bool ensurePage)
    {
        using var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("QuietMusic.Assets.minimal.js")
            ?? throw new IOException("缺少播放器界面资源。");
        using var reader = new StreamReader(stream);
        var script = await reader.ReadToEndAsync();
        var sessions = new Dictionary<string, string>();
        var seenPage = false;
        var emptyPolls = 0;
        if (ensurePage) activate.Set();
        while (true)
        {
            System.Text.Json.JsonElement targets;
            try { targets = await cdp.SendAsync("Target.getTargets"); }
            catch (Exception ex) when (seenPage && ex is IOException or OperationCanceledException or System.Net.WebSockets.WebSocketException)
            { return; }
            var pages = targets.GetProperty("targetInfos").EnumerateArray()
                .Where(t => t.GetProperty("type").GetString() == "page").ToArray();
            if (pages.Length == 0)
            {
                if (++emptyPolls >= 5)
                {
                    try { await cdp.SendAsync("Browser.close"); } catch { }
                    return;
                }
            }
            else { seenPage = true; emptyPolls = 0; }
            var shouldActivate = activate.WaitOne(0);
            var liveIds = pages.Select(p => p.GetProperty("targetId").GetString()!).ToHashSet();
            foreach (var id in sessions.Keys.Where(id => !liveIds.Contains(id)).ToArray()) sessions.Remove(id);
            foreach (var page in pages)
            {
                var id = page.GetProperty("targetId").GetString()!;
                if (!BrowserPolicy.IsMusicPage(page.GetProperty("url").GetString())) continue;
                if (shouldActivate)
                {
                    await cdp.SendAsync("Target.activateTarget", new { targetId = id });
                    shouldActivate = false;
                }
                if (sessions.ContainsKey(id)) continue;
                try
                {
                    var attached = await cdp.SendAsync("Target.attachToTarget", new { targetId = id, flatten = true });
                    var session = attached.GetProperty("sessionId").GetString()!;
                    await cdp.SendAsync("Page.enable", sessionId: session);
                    await cdp.SendAsync("Page.addScriptToEvaluateOnNewDocument", new { source = script }, session);
                    await cdp.SendAsync("Runtime.evaluate", new { expression = script }, session);
                    sessions[id] = session;
                }
                catch (IOException) { /* Navigation can destroy a target between enumeration and injection. */ }
            }
            await Task.Delay(750);
        }
    }
}
