#requires -Version 7.0
[CmdletBinding()]
param([string] $OutputDirectory)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $repoRoot 'artifacts/measurement-tests' }
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
[IO.Directory]::CreateDirectory($OutputDirectory) | Out-Null
$compiler = Join-Path $env:WINDIR 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
if (-not (Test-Path -LiteralPath $compiler -PathType Leaf)) { throw '.NET Framework C# compiler is required for the isolated load fixture.' }
$fixtureExe = Join-Path $OutputDirectory 'QuietMusicFractionalCpuFixture.exe'
& $compiler /nologo /target:exe /optimize+ "/out:$fixtureExe" (Join-Path $PSScriptRoot 'measurement/FractionalCpuFixture.cs')
if ($LASTEXITCODE -ne 0) { throw 'Controlled CPU fixture compilation failed.' }
$sampler = Join-Path $PSScriptRoot 'measure-resources.ps1'
if (-not ('QuietMusic.Measurement.NativeCpu' -as [type])) { Add-Type -Path (Join-Path $PSScriptRoot 'measurement/NativeCpu.cs') }
if (-not ('MeasurementIndependentCounter' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
public static class MeasurementIndependentCounter {
    [DllImport("kernel32.dll", SetLastError=true)] static extern IntPtr OpenProcess(uint access,bool inherit,uint pid);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool GetProcessTimes(IntPtr h,out long c,out long e,out long k,out long u);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    public static long Read(uint pid) {
        IntPtr h=OpenProcess(0x1000,false,pid);
        if(h==IntPtr.Zero)throw new Win32Exception(Marshal.GetLastWin32Error());
        try {long c,e,k,u;if(!GetProcessTimes(h,out c,out e,out k,out u))throw new Win32Exception(Marshal.GetLastWin32Error());return k+u;}
        finally {CloseHandle(h);}
    }
}
'@
}
function Assert([bool] $Condition, [string] $Message) { if (-not $Condition) { throw $Message } }
function Start-Fixture([int] $Milliseconds) {
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $fixtureExe
    $start.Arguments = $Milliseconds.ToString([Globalization.CultureInfo]::InvariantCulture)
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
    [Diagnostics.Process]::Start($start)
}
function Finish-Fixture($Fixture) {
    # Only this test's own bounded process can be terminated on a test failure.
    if (-not $Fixture.WaitForExit(15000)) { $Fixture.Kill(); $Fixture.WaitForExit() }
    $Fixture.Dispose()
}

$checks = [Collections.Generic.List[object]]::new()
$fixture = Start-Fixture 12000
try {
    $filtered = $false
    try { & $sampler -ProcessName 'NoSuchMeasurementFixture' -ProcessId $fixture.Id -DurationSeconds 10 | Out-Null }
    catch { $filtered = $_.Exception.Message -like 'No matching process*' }
    Assert $filtered 'Explicit name and PID filters must intersect, not include unrelated processes.'
    $before = [MeasurementIndependentCounter]::Read([uint32]$fixture.Id)
    $report = & $sampler -ProcessId $fixture.Id -DurationSeconds 10 -Label 'fractional-cpu' -OutputPath (Join-Path $OutputDirectory 'fractional-cpu.json') | ConvertFrom-Json
    $after = [MeasurementIndependentCounter]::Read([uint32]$fixture.Id)
    $rows = @($report.samples.processes)
    Assert ($report.incompleteCpuSampleCount -eq 0) 'Fixture CPU counters must be readable.'
    Assert (@($rows | Where-Object { $_.id -ne $fixture.Id }).Count -eq 0) 'PID-only selection must ignore default process names.'
    Assert (@($rows | Where-Object { $_.cpuDeltaSeconds -gt 0 -and $_.cpuDeltaSeconds -lt 0.5 }).Count -ge 7) 'Small CPU bursts were lost or rounded to zero.'
    Assert (@($rows | Where-Object { $_.cpuDeltaSeconds -ge 0.5 }).Count -eq 0) 'Fixture must remain below half a CPU second per sample.'
    Assert ($report.totals.cpuDeltaSeconds -gt 0.5 -and $report.totals.cpuDeltaSeconds -lt 4) 'Fractional workload accounting is outside the expected range.'
    Assert ($report.perProcess[0].counterDifferenceTicks100ns -eq 0) 'Interval CPU sum must equal raw first/last counters.'
    $independentSeconds = [double]($after-$before)/10000000.0
    Assert ([Math]::Abs($independentSeconds-$report.totals.cpuDeltaSeconds) -le 0.25) 'Independent long-window GetProcessTimes disagrees with sampler accounting.'
    $legacySum = 0.0
    $previous = $report.initialProcesses[0]
    foreach ($row in $rows) {
        # Record the historic failing expression without using it in production.
        $legacySum += [Math]::Max(0, $row.cpuSeconds - $previous.cpuSeconds)
        $previous = $row
    }
    $checks.Add([pscustomobject]@{check='fractional_cpu';passed=$true;pid=$fixture.Id;reportedCpuSeconds=$report.totals.cpuDeltaSeconds;independentCpuSeconds=$independentSeconds;legacyIntMaxCpuSeconds=$legacySum;rawBoundaryDifferenceTicks=$report.perProcess[0].counterDifferenceTicks100ns})
}
finally { Finish-Fixture $fixture }

$fixture = Start-Fixture 2500
try {
    $report = & $sampler -ProcessName $fixture.ProcessName -DurationSeconds 10 -Label 'observed-process-exit' -OutputPath (Join-Path $OutputDirectory 'exited-process.json') | ConvertFrom-Json
    $processReport = @($report.perProcess | Where-Object id -eq $fixture.Id)[0]
    Assert ($processReport.exitObserved -and $processReport.cpuComplete) 'Exit must retain a readable final CPU sample.'
    Assert ($processReport.counterDifferenceTicks100ns -eq 0) 'Final CPU work before exit must not be discarded.'
    Assert ($report.samples[-1].processCount -eq 0) 'Exited process must not remain in live process count.'
    Assert ($report.totals.cpuDeltaSeconds -gt 0) 'Short-lived fixture CPU work was lost.'
    Assert ($report.durationSeconds -ge 10) 'Sampler must report the complete requested window after a process exits.'
    $checks.Add([pscustomobject]@{check='final_exit_accounting';passed=$true;reportedCpuSeconds=$report.totals.cpuDeltaSeconds;rawBoundaryDifferenceTicks=$processReport.counterDifferenceTicks100ns})
}
finally { Finish-Fixture $fixture }

$badHandle = [QuietMusic.Measurement.NativeCpu]::Read([IntPtr]::Zero)
Assert (-not $badHandle.Readable -and $badHandle.Error -ne 0) 'Failed native CPU reads must report failure, never a readable zero.'
# PID 4 is the Windows System process. Only attempt a read-only query. If this
# test token can read it, skip the denial fixture rather than changing any ACL.
[int]$deniedError = 0
$systemHandle = [QuietMusic.Measurement.NativeCpu]::Open(4, [ref]$deniedError)
if ($systemHandle -eq [IntPtr]::Zero) {
    $report = & $sampler -ProcessId 4 -DurationSeconds 10 -Label 'unreadable-cpu' -OutputPath (Join-Path $OutputDirectory 'unreadable-cpu.json') | ConvertFrom-Json
    Assert ($report.incompleteCpuSampleCount -eq $report.sampleCount) 'Unreadable CPU intervals must be marked incomplete.'
    Assert ($null -eq $report.totals.cpuDeltaSeconds -and $null -eq $report.totals.weightedCpuPercent -and $null -eq $report.totals.cpuPercent) 'Unreadable CPU must not be reported as zero usage.'
    Assert (@($report.samples.processes | Where-Object { $null -ne $_.cpuSeconds -or $null -ne $_.cpuDeltaSeconds -or $null -ne $_.cpuPercent }).Count -eq 0) 'Unreadable per-process CPU values must remain null.'
    $checks.Add([pscustomobject]@{check='access_denied_is_unknown';passed=$true;win32Error=$deniedError})
} else {
    [QuietMusic.Measurement.NativeCpu]::Close($systemHandle)
    $checks.Add([pscustomobject]@{check='access_denied_is_unknown';skipped='Current token can read System; no permissions were changed.'})
}
$json = $checks.ToArray() | ConvertTo-Json -Depth 5
[IO.File]::WriteAllText((Join-Path $OutputDirectory 'regression-summary.json'),$json,[Text.UTF8Encoding]::new($false))
$json
