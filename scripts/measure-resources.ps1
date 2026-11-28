[CmdletBinding()]
param(
    [ValidateNotNullOrEmpty()]
    [string[]] $ProcessName = @('QuietMusic', 'iTunes'),
    [ValidateRange(10, 60)]
    [int] $DurationSeconds = 20,
    [ValidateRange(250, 5000)]
    [int] $SampleIntervalMilliseconds = 1000,
    [ValidateNotNullOrEmpty()]
    [string] $Label = 'unspecified',
    [string] $OutputPath
)

# Run separately for idle and user-started playback; this script never starts,
# pauses, changes or stops a player. It does not infer playback from CPU use.
# Example: ./scripts/measure-resources.ps1 -Label 'idle' -OutputPath artifacts/idle.json
# Match exact executable process names only (without .exe), not window titles.
# The defaults include both the frontend AND its required native audio backend.
# Working sets include shared pages: adding them can double-count shared memory.
# Private bytes measure committed private virtual memory, not resident RAM.
# CPU percentages are interval deltas divided by all logical CPU capacity.
# Child processes with other names are not included; list their names explicitly
# when measuring a backend that actually uses additional helper processes.

$ErrorActionPreference = 'Stop'
foreach ($name in $ProcessName) {
    if ($name -notmatch '^[A-Za-z0-9_.-]+$' -or $name.EndsWith('.exe', [StringComparison]::OrdinalIgnoreCase)) {
        throw "Use exact process names without wildcards or the .exe suffix: $name"
    }
}
$ProcessName = @($ProcessName | Select-Object -Unique)
$logicalProcessors = [Environment]::ProcessorCount
$samples = [Collections.Generic.List[object]]::new()
$clock = [Diagnostics.Stopwatch]::StartNew()

function Get-Snapshot {
    $result = @{}
    foreach ($process in @(Get-Process -Name $ProcessName -ErrorAction SilentlyContinue)) {
        try {
            $process.Refresh()
            # Guard against a PID being reused between samples.
            $startUtc = $process.StartTime.ToUniversalTime()
            $key = '{0}:{1}' -f $process.Id, $startUtc.Ticks
            $result[$key] = [pscustomobject]@{
                id = $process.Id
                name = $process.ProcessName
                startedAtUtc = $startUtc.ToString('o')
                cpuSeconds = $process.TotalProcessorTime.TotalSeconds
                workingSetBytes = $process.WorkingSet64
                privateBytes = $process.PrivateMemorySize64
            }
        }
        catch [InvalidOperationException] { } # Process exited while being sampled.
        catch [ComponentModel.Win32Exception] { } # A process became inaccessible.
        finally { $process.Dispose() }
    }
    return $result
}

function Get-Statistics([object[]] $Values) {
    $sorted = @($Values | Sort-Object)
    if ($sorted.Count -eq 0) { return $null }
    $middle = [int][Math]::Floor($sorted.Count / 2)
    $median = if ($sorted.Count % 2) { $sorted[$middle] } else { ($sorted[$middle - 1] + $sorted[$middle]) / 2 }
    [pscustomobject]@{
        median = [Math]::Round([double]$median, 3)
        p95 = [Math]::Round([double]$sorted[[int][Math]::Ceiling($sorted.Count * 0.95) - 1], 3)
        maximum = [Math]::Round([double]$sorted[-1], 3)
    }
}

$previous = Get-Snapshot
$previousTime = $clock.Elapsed.TotalSeconds
$previousUtc = [DateTime]::UtcNow
$startedUtc = $previousUtc
while ($clock.Elapsed.TotalSeconds -lt $DurationSeconds) {
    $remainingMilliseconds = [int][Math]::Ceiling(($DurationSeconds - $clock.Elapsed.TotalSeconds) * 1000)
    Start-Sleep -Milliseconds ([Math]::Min($SampleIntervalMilliseconds, [Math]::Max(1, $remainingMilliseconds)))
    $current = Get-Snapshot
    $currentTime = $clock.Elapsed.TotalSeconds
    $currentUtc = [DateTime]::UtcNow
    $intervalSeconds = $currentTime - $previousTime
    $processSamples = @(
        foreach ($key in $current.Keys) {
            $item = $current[$key]
            $cpuDelta = 0.0
            if ($previous.ContainsKey($key)) {
                $cpuDelta = [Math]::Max(0, $item.cpuSeconds - $previous[$key].cpuSeconds)
            }
            elseif ([DateTime]::Parse($item.startedAtUtc).ToUniversalTime() -ge $previousUtc) {
                # Include CPU consumed by a process started during this interval.
                $cpuDelta = $item.cpuSeconds
            }
            [pscustomobject]@{
                id = $item.id
                name = $item.name
                startedAtUtc = $item.startedAtUtc
                workingSetMiB = [Math]::Round($item.workingSetBytes / 1MB, 3)
                privateMiB = [Math]::Round($item.privateBytes / 1MB, 3)
                cpuPercent = [Math]::Round(100 * $cpuDelta / $intervalSeconds / $logicalProcessors, 3)
            }
        }
    )
    $samples.Add([pscustomobject]@{
        elapsedSeconds = [Math]::Round($currentTime, 3)
        intervalSeconds = [Math]::Round($intervalSeconds, 3)
        processCount = $processSamples.Count
        workingSetMiB = [Math]::Round([double](($processSamples | Measure-Object -Property workingSetMiB -Sum).Sum), 3)
        privateMiB = [Math]::Round([double](($processSamples | Measure-Object -Property privateMiB -Sum).Sum), 3)
        cpuPercent = [Math]::Round([double](($processSamples | Measure-Object -Property cpuPercent -Sum).Sum), 3)
        processes = $processSamples
    })
    $previous = $current
    $previousTime = $currentTime
    $previousUtc = $currentUtc
}
$clock.Stop()
if (-not ($samples | Where-Object processCount -gt 0)) {
    throw "No matching process was observed: $($ProcessName -join ', '). Start the intended player first."
}

$processTotals = @(
    foreach ($group in ($samples.processes | Group-Object -Property id, startedAtUtc)) {
        $rows = @($group.Group)
        [pscustomobject]@{
            id = $rows[0].id
            name = $rows[0].name
            startedAtUtc = $rows[0].startedAtUtc
            observedSampleCount = $rows.Count
            workingSetMiB = Get-Statistics $rows.workingSetMiB
            privateMiB = Get-Statistics $rows.privateMiB
            cpuPercent = Get-Statistics $rows.cpuPercent
        }
    }
)
$report = [pscustomobject]@{
    label = $Label
    startedAtUtc = $startedUtc.ToString('o')
    durationSeconds = [Math]::Round($clock.Elapsed.TotalSeconds, 3)
    requestedProcessNames = $ProcessName
    observedProcessNames = @($processTotals.name | Sort-Object -Unique)
    missingProcessNames = @($ProcessName | Where-Object { $_ -notin $processTotals.name })
    logicalProcessorCount = $logicalProcessors
    sampleCount = $samples.Count
    notes = @(
        'Playback state is supplied by the operator, not inferred by this script.'
        'Working-set sum can double-count shared pages. Private bytes are committed private memory, not resident RAM.'
        'CPU is normalized to the capacity of all logical processors. Short-lived processes that exit between samples may be missed.'
        'Only the explicitly named processes are included; helper processes with different names must be requested separately.'
    )
    totals = [pscustomobject]@{
        processCount = Get-Statistics $samples.processCount
        workingSetMiB = Get-Statistics $samples.workingSetMiB
        privateMiB = Get-Statistics $samples.privateMiB
        cpuPercent = Get-Statistics $samples.cpuPercent
    }
    perProcess = $processTotals
    samples = $samples.ToArray()
}
$json = $report | ConvertTo-Json -Depth 8
if ($OutputPath) {
    $absoluteOutput = [IO.Path]::GetFullPath($OutputPath)
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($absoluteOutput)) | Out-Null
    [IO.File]::WriteAllText($absoluteOutput, $json, [Text.UTF8Encoding]::new($false))
}
$json
