using System;
using System.Diagnostics;
using System.Threading;

// Test-owned process only: about 80 ms work per 500 ms, not a full-core burner.
// A normal one-second sample contains far less than 0.5 CPU seconds, exposing
// integer truncation/rounding that a saturated CPU regression would miss.
internal static class FractionalCpuFixture
{
    private static double sink;
    private static int Main(string[] args)
    {
        int duration;
        if (args.Length != 1 || !int.TryParse(args[0], out duration) || duration < 100 || duration > 15000) return 2;
        var lifetime = Stopwatch.StartNew();
        while (lifetime.ElapsedMilliseconds < duration)
        {
            var cycle = Stopwatch.StartNew();
            while (cycle.ElapsedMilliseconds < 80 && lifetime.ElapsedMilliseconds < duration)
            {
                for (int i = 1; i < 1000; ++i) sink += Math.Sqrt(i);
            }
            int remaining = Math.Min(500 - (int)cycle.ElapsedMilliseconds, duration - (int)lifetime.ElapsedMilliseconds);
            if (remaining > 0) Thread.Sleep(remaining);
        }
        GC.KeepAlive(sink);
        return 0;
    }
}
