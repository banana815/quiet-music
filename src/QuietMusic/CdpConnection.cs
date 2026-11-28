using System.Collections.Concurrent;
using System.Net.WebSockets;
using System.Text.Json;

namespace QuietMusic;

// One receive pump multiplexes replies while Edge independently sends events.
internal sealed class CdpConnection : IAsyncDisposable
{
    private readonly ClientWebSocket socket = new();
    private readonly SemaphoreSlim sender = new(1, 1);
    private readonly CancellationTokenSource lifetime = new();
    private readonly ConcurrentDictionary<int, TaskCompletionSource<JsonElement>> pending = new();
    private Task? receiver;
    private int sequence;

    public async Task ConnectAsync(Uri uri)
    {
        if (!uri.IsLoopback || uri.Scheme != "ws")
            throw new InvalidOperationException("Only a local Edge debugging endpoint is allowed.");
        using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(10));
        await socket.ConnectAsync(uri, timeout.Token);
        receiver = ReceiveAsync();
    }

    public async Task<JsonElement> SendAsync(string method, object? parameters = null, string? sessionId = null)
    {
        var id = Interlocked.Increment(ref sequence);
        var reply = new TaskCompletionSource<JsonElement>(TaskCreationOptions.RunContinuationsAsynchronously);
        pending[id] = reply;
        try
        {
            var bytes = JsonSerializer.SerializeToUtf8Bytes(new { id, method, @params = parameters ?? new { }, sessionId },
                new JsonSerializerOptions { DefaultIgnoreCondition = System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull });
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token);
            timeout.CancelAfter(TimeSpan.FromSeconds(10));
            await sender.WaitAsync(timeout.Token);
            try { await socket.SendAsync(bytes, WebSocketMessageType.Text, true, timeout.Token); }
            finally { sender.Release(); }
            return await reply.Task.WaitAsync(timeout.Token);
        }
        finally { pending.TryRemove(id, out _); }
    }

    private async Task ReceiveAsync()
    {
        var buffer = new byte[32 * 1024];
        Exception failure = new IOException("Edge has closed the connection.");
        try
        {
            while (!lifetime.IsCancellationRequested)
            {
                using var message = new MemoryStream();
                WebSocketReceiveResult chunk;
                do
                {
                    chunk = await socket.ReceiveAsync(buffer, lifetime.Token);
                    if (chunk.MessageType == WebSocketMessageType.Close) return;
                    message.Write(buffer, 0, chunk.Count);
                    if (message.Length > 16 * 1024 * 1024) throw new IOException("Oversized Edge response.");
                } while (!chunk.EndOfMessage);
                using var document = JsonDocument.Parse(message.ToArray());
                var root = document.RootElement;
                if (!root.TryGetProperty("id", out var id) || !pending.TryRemove(id.GetInt32(), out var reply)) continue;
                if (root.TryGetProperty("error", out var error))
                    reply.TrySetException(new IOException(error.GetProperty("message").GetString()));
                else reply.TrySetResult(root.GetProperty("result").Clone());
            }
        }
        catch (Exception exception) { failure = exception; }
        finally
        {
            lifetime.Cancel();
            foreach (var reply in pending.Values) reply.TrySetException(failure);
        }
    }

    public async ValueTask DisposeAsync()
    {
        lifetime.Cancel();
        socket.Abort();
        if (receiver is not null) await receiver;
        socket.Dispose();
        sender.Dispose();
        lifetime.Dispose();
    }
}
