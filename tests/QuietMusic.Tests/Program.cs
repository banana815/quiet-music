using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Net.WebSockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using QuietMusic;

var tests = new (string Name, Func<Task> Run)[]
{
    ("Music origin allowlist", TestOrigins),
    ("Local endpoint validation", TestEndpoints),
    ("CDP command shape and multiplexing", TestMultiplexing),
    ("CDP fragmented replies", TestFragmentation),
    ("CDP protocol error propagation", TestError),
    ("CDP browser close releases pending requests", TestClose),
    ("CDP disposal releases pending requests", TestDispose),
    ("CDP request timeout and recovery", TestTimeout),
};
var failures = 0;
foreach (var test in tests)
{
    try { await test.Run().WaitAsync(TimeSpan.FromSeconds(20)); Console.WriteLine($"PASS {test.Name}"); }
    catch (Exception exception) { failures++; Console.Error.WriteLine($"FAIL {test.Name}: {exception}"); }
}
Console.WriteLine($"{tests.Length - failures}/{tests.Length} tests passed.");
return failures == 0 ? 0 : 1;

static Task TestOrigins()
{
    foreach (var accepted in new[] { BrowserPolicy.StartUrl, "https://music.apple.com/us/album/example/123", "https://MUSIC.APPLE.COM:443/" })
        Check(BrowserPolicy.IsMusicPage(accepted), $"Expected official origin: {accepted}");
    foreach (var rejected in new string?[]
    {
        null, "", "/cn/search", "http://music.apple.com/", "https://music.apple.com.attacker.example/",
        "https://music.apple.com@attacker.example/", "https://attacker.example/music.apple.com",
        "https://appleid.apple.com/", "https://music.apple.com:8443/", "https://name@music.apple.com/",
        "file:///C:/music.apple.com", "javascript:alert(1)", "https://music.apple.com./"
    }) Check(!BrowserPolicy.IsMusicPage(rejected), $"Unexpected allowed origin: {rejected}");
    return Task.CompletedTask;
}

static async Task TestEndpoints()
{
    var endpoint = BrowserPolicy.ParseEndpoint(["47812", "/devtools/browser/01234567-abcd-0123-abcd-0123456789ab"]);
    Check(endpoint.Scheme == "ws" && endpoint.Host == "127.0.0.1" && endpoint.Port == 47812, "Endpoint must remain loopback.");
    foreach (var rejected in new string[][]
    {
        [], ["123"], ["0", "/devtools/browser/id"], ["65536", "/devtools/browser/id"],
        ["not-a-port", "/devtools/browser/id"], ["123", "//example.com/"],
        ["123", "/devtools/browser/id?redirect=example.com"], ["123", "/devtools/browser/../id"],
        ["123", "/devtools/browser/id\r\nHost: example.com"], ["123", "/json"]
    }) await Throws<IOException>(() => Task.FromResult(BrowserPolicy.ParseEndpoint(rejected)));
    await using var cdp = new CdpConnection();
    await Throws<InvalidOperationException>(() => cdp.ConnectAsync(new Uri("ws://example.com:9222/devtools/browser/id")));
    await Throws<InvalidOperationException>(() => cdp.ConnectAsync(new Uri("wss://127.0.0.1:9222/devtools/browser/id")));
}

static async Task TestMultiplexing()
{
    await using var server = new LocalWebSocketServer();
    await using var cdp = new CdpConnection();
    var accept = server.AcceptAsync();
    await cdp.ConnectAsync(server.Uri);
    using var socket = await accept;
    var first = cdp.SendAsync("Target.getTargets");
    var second = cdp.SendAsync("Runtime.evaluate", new { expression = "1 + 1" }, "session-1");
    var requestA = await Receive(socket);
    var requestB = await Receive(socket);
    var requests = new[] { requestA, requestB };
    var browserRequest = requests.Single(r => r.GetProperty("method").GetString() == "Target.getTargets");
    var pageRequest = requests.Single(r => r.GetProperty("method").GetString() == "Runtime.evaluate");
    Check(!browserRequest.TryGetProperty("sessionId", out _), "Browser command must omit sessionId; Edge rejects null.");
    Check(pageRequest.GetProperty("sessionId").GetString() == "session-1", "Page session is missing.");
    Check(pageRequest.GetProperty("params").GetProperty("expression").GetString() == "1 + 1", "Parameters changed.");
    await Send(socket, new { method = "Target.targetCreated", @params = new { } });
    await Send(socket, new { id = 999999, result = new { ignored = true } });
    await Send(socket, new { id = pageRequest.GetProperty("id").GetInt32(), result = new { value = 2 } });
    await Send(socket, new { id = browserRequest.GetProperty("id").GetInt32(), result = new { targetInfos = Array.Empty<object>() } });
    Check((await second).GetProperty("value").GetInt32() == 2, "Out-of-order reply routed to wrong request.");
    Check((await first).GetProperty("targetInfos").GetArrayLength() == 0, "Browser reply routed to wrong request.");
}

static async Task TestFragmentation()
{
    await using var server = new LocalWebSocketServer();
    await using var cdp = new CdpConnection();
    var accept = server.AcceptAsync();
    await cdp.ConnectAsync(server.Uri);
    using var socket = await accept;
    var response = cdp.SendAsync("Runtime.evaluate");
    var request = await Receive(socket);
    var payload = new string('中', 40000);
    var bytes = JsonSerializer.SerializeToUtf8Bytes(new { id = request.GetProperty("id").GetInt32(), result = new { value = payload } });
    for (var offset = 0; offset < bytes.Length; offset += 1573)
    {
        var count = Math.Min(1573, bytes.Length - offset);
        await socket.SendAsync(bytes.AsMemory(offset, count), WebSocketMessageType.Text, offset + count == bytes.Length, CancellationToken.None);
    }
    Check((await response).GetProperty("value").GetString() == payload, "Fragmented Unicode response was corrupted.");
}

static async Task TestError()
{
    await using var server = new LocalWebSocketServer();
    await using var cdp = new CdpConnection();
    var accept = server.AcceptAsync();
    await cdp.ConnectAsync(server.Uri);
    using var socket = await accept;
    var response = cdp.SendAsync("Invalid.method");
    var request = await Receive(socket);
    await Send(socket, new { id = request.GetProperty("id").GetInt32(), error = new { code = -32601, message = "Method not found" } });
    var error = await Throws<IOException>(() => response);
    Check(error.Message == "Method not found", "Protocol error detail lost.");
    var next = cdp.SendAsync("Target.getTargets");
    request = await Receive(socket);
    await Send(socket, new { id = request.GetProperty("id").GetInt32(), result = new { ok = true } });
    Check((await next).GetProperty("ok").GetBoolean(), "One command error broke the connection.");
}

static async Task TestClose()
{
    await using var server = new LocalWebSocketServer();
    await using var cdp = new CdpConnection();
    var accept = server.AcceptAsync();
    await cdp.ConnectAsync(server.Uri);
    using var socket = await accept;
    var response = cdp.SendAsync("Target.getTargets");
    await Receive(socket);
    await socket.CloseOutputAsync(WebSocketCloseStatus.NormalClosure, "Browser exiting", CancellationToken.None);
    await MustFailPromptly(response);
}

static async Task TestDispose()
{
    await using var server = new LocalWebSocketServer();
    var cdp = new CdpConnection();
    var accept = server.AcceptAsync();
    await cdp.ConnectAsync(server.Uri);
    using var socket = await accept;
    var response = cdp.SendAsync("Target.getTargets");
    await Receive(socket);
    await cdp.DisposeAsync();
    await MustFailPromptly(response);
}

static async Task TestTimeout()
{
    await using var server = new LocalWebSocketServer();
    await using var cdp = new CdpConnection();
    var accept = server.AcceptAsync();
    await cdp.ConnectAsync(server.Uri);
    using var socket = await accept;
    var timer = Stopwatch.StartNew();
    var response = cdp.SendAsync("Runtime.evaluate");
    var timedOutRequest = await Receive(socket);
    await Throws<OperationCanceledException>(() => response);
    Check(timer.Elapsed >= TimeSpan.FromSeconds(8) && timer.Elapsed < TimeSpan.FromSeconds(15), "Request timeout is not bounded.");
    // A late reply must be ignored rather than consuming the next request's response.
    await Send(socket, new { id = timedOutRequest.GetProperty("id").GetInt32(), result = new { stale = true } });
    var next = cdp.SendAsync("Target.getTargets");
    var request = await Receive(socket);
    await Send(socket, new { id = request.GetProperty("id").GetInt32(), result = new { fresh = true } });
    Check((await next).GetProperty("fresh").GetBoolean(), "Timeout prevented subsequent commands.");
}

static async Task MustFailPromptly(Task task)
{
    try { await task.WaitAsync(TimeSpan.FromSeconds(2)); }
    catch (Exception exception) when (exception is IOException or OperationCanceledException or WebSocketException) { return; }
    throw new Exception("Pending request was not promptly failed on connection close.");
}

static async Task<T> Throws<T>(Func<Task> action) where T : Exception
{
    try { await action(); }
    catch (T exception) { return exception; }
    throw new Exception($"Expected {typeof(T).Name}.");
}

static void Check(bool condition, string message)
{
    if (!condition) throw new Exception(message);
}

static async Task<JsonElement> Receive(WebSocket socket)
{
    using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(5));
    using var stream = new MemoryStream();
    var buffer = new byte[4096];
    WebSocketReceiveResult chunk;
    do
    {
        chunk = await socket.ReceiveAsync(buffer, timeout.Token);
        if (chunk.MessageType == WebSocketMessageType.Close) throw new IOException("Test socket closed.");
        stream.Write(buffer, 0, chunk.Count);
    } while (!chunk.EndOfMessage);
    using var json = JsonDocument.Parse(stream.ToArray());
    return json.RootElement.Clone();
}

static Task Send(WebSocket socket, object value) =>
    socket.SendAsync(JsonSerializer.SerializeToUtf8Bytes(value), WebSocketMessageType.Text, true, CancellationToken.None);

// No HTTP.sys registration, administrator privileges, network service or test package required.
sealed class LocalWebSocketServer : IAsyncDisposable
{
    private readonly TcpListener listener = new(IPAddress.Loopback, 0);
    private TcpClient? client;
    public Uri Uri { get; }

    public LocalWebSocketServer()
    {
        listener.Start();
        Uri = new Uri($"ws://127.0.0.1:{((IPEndPoint)listener.LocalEndpoint).Port}/devtools/browser/test");
    }

    public async Task<WebSocket> AcceptAsync()
    {
        using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(5));
        client = await listener.AcceptTcpClientAsync(timeout.Token);
        var stream = client.GetStream();
        var request = new StringBuilder();
        var buffer = new byte[1];
        while (!request.ToString().EndsWith("\r\n\r\n", StringComparison.Ordinal))
        {
            if (await stream.ReadAsync(buffer, timeout.Token) == 0) throw new IOException("Incomplete test handshake.");
            request.Append((char)buffer[0]);
            if (request.Length > 8192) throw new IOException("Oversized test handshake.");
        }
        var key = request.ToString().Split("\r\n")
            .Single(line => line.StartsWith("Sec-WebSocket-Key:", StringComparison.OrdinalIgnoreCase))
            .Split(':', 2)[1].Trim();
        var accept = Convert.ToBase64String(SHA1.HashData(Encoding.ASCII.GetBytes(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")));
        await stream.WriteAsync(Encoding.ASCII.GetBytes($"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {accept}\r\n\r\n"), timeout.Token);
        return WebSocket.CreateFromStream(stream, isServer: true, subProtocol: null, keepAliveInterval: TimeSpan.FromSeconds(30));
    }

    public ValueTask DisposeAsync()
    {
        client?.Dispose();
        listener.Stop();
        return ValueTask.CompletedTask;
    }
}
