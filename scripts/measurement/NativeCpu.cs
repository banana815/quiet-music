using System;
using System.Diagnostics;
using System.Runtime.InteropServices;

namespace QuietMusic.Measurement
{
    public sealed class CpuReading
    {
        public bool Readable;
        public int Error;
        public long CreationTicks100ns, ExitTicks100ns, KernelTicks100ns, UserTicks100ns, Counter;
    }

    // Read-only handles remain valid after process exit, so the sampler can
    // account for the final interval without confusing a reused PID with it.
    public static class NativeCpu
    {
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern IntPtr OpenProcess(uint access, bool inherit, uint processId);
        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetProcessTimes(IntPtr process, out long creation,
            out long exit, out long kernel, out long user);
        [DllImport("kernel32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool CloseHandle(IntPtr handle);

        public static IntPtr Open(uint processId, out int error)
        {
            IntPtr handle = OpenProcess(0x1000, false, processId); // PROCESS_QUERY_LIMITED_INFORMATION
            error = handle == IntPtr.Zero ? Marshal.GetLastWin32Error() : 0;
            return handle;
        }
        public static CpuReading Read(IntPtr handle)
        {
            var reading = new CpuReading();
            reading.Readable = GetProcessTimes(handle, out reading.CreationTicks100ns,
                out reading.ExitTicks100ns, out reading.KernelTicks100ns, out reading.UserTicks100ns);
            reading.Error = reading.Readable ? 0 : Marshal.GetLastWin32Error();
            reading.Counter = Stopwatch.GetTimestamp();
            return reading;
        }
        public static void Close(IntPtr handle)
        {
            if (handle != IntPtr.Zero) CloseHandle(handle);
        }
    }
}
