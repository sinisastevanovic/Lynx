# Runs the benchmarks of the RenderBench project and collects their results under one label.
# Used to measure a rendering change: run it before the change and after it, then compare the two
# labels with tools/bench-compare.ps1.
#
#   tools/bench.ps1 [-Label <name>] [-Bench quick|full|<name>,...] [-Runs <count>] [-Configuration Release|Debug]
#       [-BuildDirectory <folder>] [-NoBuild] [-Set <name>=<number>,...]
#
# Which benchmarks: two sets have names, and a set can stand next to single benchmarks.
#   quick: four scenes that between them go through most of the renderer, in a little over a minute.
#          For a change while it is being worked on: Sponza (a small scene, where a pass that every
#          frame pays for shows), Crowd (bound by the CPU), Dense (detailed meshes and their levels),
#          Alderwood (terrain, scattered trees, foliage, wind, grass and shadows of all of it).
#   full:  those and the rest, in about four minutes. For the end of a step, and for a change to
#          something every scene goes through. This is what runs when nothing is said.
# Meadow and Alder are in neither: Alderwood walks the same path through the same grass and draws
# the same tree. They still run when named.
#
# What a frame costs is reported as two numbers and the larger of them:
#   CPU: the time from one frame to the next without the time spent waiting for the GPU.
#   GPU: the time the GPU needs for the frame's commands.
#   Frame: the larger of the two, which is what limits the frame rate. "Bound by" says which one it is.
# The time from one frame to the next is not used as it is. When the GPU is the slower of the two, the CPU
# runs ahead and then waits, so frames come alternately short and long, and their time says little.
#
# Each benchmark is run several times, and the runs are combined frame by frame. A benchmark renders
# the same frames in every run, so frame N costs the same each time, and whatever else the machine
# does can only add to it: on a 240 Hz desktop the compositor takes about 0.4 ms of GPU time at every
# refresh, which lands inside more than half of all frames. Taking the smallest time of frame N across
# the runs removes that, and the median over all frames is the "clean" time of the benchmark. With five
# runs about 93 % of the frames are undisturbed in at least one run. Fewer runs read measurably higher,
# so only compare results made with the same number of runs.
#
# A benchmark of a forest is run three times, not five, unless -Runs says otherwise: its frames take
# 6 to 12 ms, of which the compositor's 0.4 ms is little, its runs repeat within 2 %, and it takes
# the longest to load. So a benchmark has the same number of runs in either set, and a result of the
# quick set can be compared with one of the full set.
#
# The pictures of all runs are compared to check that the benchmark renders the same frames every time.
# A few pixels may differ by the smallest step of a colour, see Test-SamePicture.
#
# Results go to samples/RenderBench/temp/bench/<label>/<benchmark>/: result.json and the pictures.
# The label defaults to the current commit, with "-dirty" appended when there are uncommitted changes.
# The exit code is 1 if a run failed or wrote errors to the engine log.
param(
    [string]$Label = "",
    [string[]]$Bench = @("full"),

    # Zero for the usual number of the benchmark, see above.
    [int]$Runs = 0,
    [ValidateSet("Release", "Debug")][string]$Configuration = "Release",
    [string]$BuildDirectory = "",
    [switch]$NoBuild,
    [string[]]$Set = @()
)

$ErrorActionPreference = "Stop"

# Started with "powershell -File", a comma-separated list arrives as one string.
$Bench = @($Bench | ForEach-Object { $_ -split "," } | Where-Object { $_ -ne "" })

$benchSets = @{
    quick = @("sponza", "crowd", "dense", "alderwood")
    full = @("features", "sponza", "grid", "crowd", "blocks", "dense", "trees", "terrain", "motion", "forest", "alderwood")
}
$Bench = @($Bench | ForEach-Object { if ($benchSets.ContainsKey($_)) { $benchSets[$_] } else { $_ } } | Select-Object -Unique)

# The benchmarks of a forest, which are run three times.
$forestBenchmarks = @("trees", "forest", "meadow", "alderwood")
$Set = @($Set | ForEach-Object { $_ -split "," } | Where-Object { $_ -ne "" })

$engineRoot = Split-Path -Parent $PSScriptRoot
$projectRoot= Join-Path $engineRoot "samples\RenderBench"
$projectFile = Join-Path $projectRoot "RenderBench.lxproj"
$engineLog = Join-Path $projectRoot "temp\engine.log"

# The engine is built as part of a game project. By default that is the sandbox game next to the engine.
if ($BuildDirectory -eq "") {
    $BuildDirectory = Join-Path (Split-Path -Parent $engineRoot) "LynxSandboxGame\build"
}
$executable = Join-Path $BuildDirectory "bin\$Configuration\RenderBench.exe"

$commit = (git -C $engineRoot rev-parse --short HEAD).Trim()
$isDirty = [bool](git -C $engineRoot status --porcelain --untracked-files=no)
if ($Label -eq "") {
    $Label = $commit
    if ($isDirty) { $Label += "-dirty" }
}

if (-not $NoBuild) {
    "Building RenderBench ($Configuration)..."
    $buildOutput = cmake --build $BuildDirectory --config $Configuration --target RenderBench 2>&1
    if ($LASTEXITCODE -ne 0) {
        $buildOutput | Select-String -Pattern "error" | Select-Object -First 30
        "Build failed."
        exit 1
    }
}

if (-not (Test-Path $executable)) {
    "Not found: $executable"
    exit 1
}

# Two runs of the same code may differ in a few pixels by the smallest step a colour can take. The GPU
# decides which instances are drawn, and the order it lists them in differs from run to run, so where two
# surfaces share a pixel at the same depth, either may win. Measured on 25 November 2026: 2 pixels of
# Grid and 47 of Trees, by 1 or 2 of 255. A change that breaks something moves thousands of pixels by far more.
$mostDifferentPixels = 100
$largestDifference = 2

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public static class RunPictures
{
    static byte[] Pixels(string path, out int width, out int height)
    {
        using (var bitmap = new Bitmap(path))
        {
            width = bitmap.Width;
            height = bitmap.Height;
            BitmapData data = bitmap.LockBits(new Rectangle(0, 0, width, height), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            var pixels = new byte[width * height * 4];
            Marshal.Copy(data.Scan0, pixels, 0, pixels.Length);
            bitmap.UnlockBits(data);
            return pixels;
        }
    }

    // How many pixels of two pictures differ, and by how much at most in one channel. Pictures of
    // different sizes differ in every pixel.
    public static void Compare(string first, string second, out long differentPixels, out int largestDifference)
    {
        int width, height, otherWidth, otherHeight;
        byte[] a = Pixels(first, out width, out height);
        byte[] b = Pixels(second, out otherWidth, out otherHeight);
        differentPixels = 0;
        largestDifference = 0;
        if (width != otherWidth || height != otherHeight)
        {
            differentPixels = (long)width * height;
            largestDifference = 255;
            return;
        }

        for (int pixel = 0; pixel < a.Length; pixel += 4)
        {
            int largest = 0;
            for (int channel = 0; channel < 4; channel++)
                largest = Math.Max(largest, Math.Abs(a[pixel + channel] - b[pixel + channel]));
            if (largest > 0)
            {
                differentPixels++;
                largestDifference = Math.Max(largestDifference, largest);
            }
        }
    }
}
'@

# True if two pictures are the same but for the few pixels described above.
function Test-SamePicture($first, $second) {
    [long]$differentPixels = 0
    [int]$largest = 0
    [RunPictures]::Compare($first, $second, [ref]$differentPixels, [ref]$largest)
    return ($differentPixels -le $mostDifferentPixels) -and ($largest -le $largestDifference)
}

# The median of the smallest value each frame has in any run, for one column of the runs' frames.csv.
function Get-CleanMedian($tables, $column, $frameCount) {
    $values = New-Object double[] $frameCount
    for ($frame = 0; $frame -lt $frameCount; $frame++) {
        $smallest = [double]::MaxValue
        foreach ($table in $tables) {
            $value = [double]$table[$frame].$column
            if ($value -lt $smallest) { $smallest = $value }
        }
        $values[$frame] = $smallest
    }
    [array]::Sort($values)
    return $values[[int][math]::Floor(($frameCount - 1) / 2)]
}

# The same for the time of a frame without the time the CPU spent waiting for the GPU in it.
function Get-CleanCpuMedian($tables, $frameCount) {
    $values = New-Object double[] $frameCount
    for ($frame = 0; $frame -lt $frameCount; $frame++) {
        $smallest = [double]::MaxValue
        foreach ($table in $tables) {
            $value = [double]$table[$frame].FrameMs - [double]$table[$frame]."Cpu.WaitForGpu"
            if ($value -lt $smallest) { $smallest = $value }
        }
        $values[$frame] = $smallest
    }
    [array]::Sort($values)
    return $values[[int][math]::Floor(($frameCount - 1) / 2)]
}

$labelDirectory = Join-Path $projectRoot "temp\bench\$Label"
$failed = $false
$summary = @()

foreach ($benchName in $Bench) {
    $benchDirectory = Join-Path $labelDirectory $benchName
    if (Test-Path $benchDirectory) { Remove-Item -Recurse -Force $benchDirectory }

    $runCount = if ($Runs -gt 0) { $Runs } elseif ($forestBenchmarks -contains $benchName) { 3 } else { 5 }
    $runResults = @()
    for ($run = 1; $run -le $runCount; $run++) {
        $runDirectory = Join-Path $benchDirectory "run$run"
        $arguments = @("`"$projectFile`"", "--bench=bench/$benchName.json", "--bench-out=`"$runDirectory`"")
        foreach ($assignment in $Set) { $arguments += "--bench-set=$assignment" }

        # No console window of its own: a new one would come to the front at every run and take the
        # keyboard away from whatever else is being done on the machine. What the run prints goes to
        # files instead, its log is copied below. The game's own window stays in the background too,
        # which the engine does for a benchmark.
        $printed = Join-Path ([IO.Path]::GetTempPath()) "lynx-bench-printed.txt"
        $process = Start-Process -FilePath $executable -ArgumentList $arguments -WorkingDirectory $projectRoot -PassThru -Wait `
            -NoNewWindow -RedirectStandardOutput $printed -RedirectStandardError "$printed.errors"
        $resultFile = Join-Path $runDirectory "bench.json"

        # The log is overwritten by the next run, so each run keeps its own copy.
        $problems = @()
        if (Test-Path $engineLog) {
            if (Test-Path $runDirectory) { Copy-Item $engineLog (Join-Path $runDirectory "engine.log") }
            $problems = @(Select-String -Path $engineLog -Pattern "\[error\]", "\[critical\]", "NVRHI:" | Select-Object -First 10)
        }

        if ($process.ExitCode -ne 0 -or -not (Test-Path $resultFile)) {
            "${benchName}: run $run failed with exit code $($process.ExitCode)."
            $problems | ForEach-Object { "    " + $_.Line }
            $failed = $true
            continue
        }
        if ($problems.Count -gt 0) {
            "${benchName}: run $run wrote errors to the log:"
            $problems | ForEach-Object { "    " + $_.Line }
            $failed = $true
        }

        $runResults += [pscustomobject]@{
            Run = $run
            Directory = $runDirectory
            Result = Get-Content $resultFile -Raw | ConvertFrom-Json
        }
    }

    if ($runResults.Count -eq 0) { continue }

    # The run in the middle stands for the benchmark: it is less affected by a single disturbed run than the mean.
    $sorted = @($runResults | Sort-Object { $_.Result.FrameMs.Median })
    $chosen = $sorted[[int][math]::Floor(($sorted.Count - 1) / 2)]

    # The same pictures in every run show that the benchmark is repeatable. Most are identical, which
    # their hashes show at once. The rest are compared pixel by pixel, see Test-SamePicture.
    $picturesMatch = $true
    foreach ($picture in $chosen.Result.Screenshots) {
        $chosenPicture = Join-Path $chosen.Directory $picture
        $chosenHash = (Get-FileHash $chosenPicture -Algorithm SHA256).Hash
        foreach ($run in $runResults) {
            $runPicture = Join-Path $run.Directory $picture
            if ((Get-FileHash $runPicture -Algorithm SHA256).Hash -eq $chosenHash) { continue }
            if (-not (Test-SamePicture $chosenPicture $runPicture)) { $picturesMatch = $false }
        }
        Copy-Item $chosenPicture (Join-Path $benchDirectory $picture)
    }

    # Combine the runs frame by frame, see the top of this file.
    $tables = @($runResults | ForEach-Object { , @(Import-Csv (Join-Path $_.Directory "frames.csv")) })
    $frameCount = [int](($tables | ForEach-Object { $_.Count } | Measure-Object -Minimum).Minimum)
    $clean = [ordered]@{ FrameMs = 0.0; CpuFrameMs = 0.0; GpuFrameMs = 0.0; BoundBy = ""; GpuMs = [ordered]@{}; CpuMs = [ordered]@{} }
    foreach ($column in $tables[0][0].PSObject.Properties.Name) {
        if ($column -eq "Frame") { continue }
        $inEveryRun = @($tables | Where-Object { $null -eq $_[0].$column }).Count -eq 0
        if (-not $inEveryRun) { continue }

        $median = Get-CleanMedian $tables $column $frameCount
        if ($column -eq "FrameMs") { continue }
        elseif ($column.StartsWith("Gpu.")) { $clean.GpuMs[$column.Substring(4)] = $median }
        elseif ($column.StartsWith("Cpu.")) { $clean.CpuMs[$column.Substring(4)] = $median }
    }

    # The frame is as long as the slower of the two sides needs, see the top of this file.
    $clean.CpuFrameMs = Get-CleanCpuMedian $tables $frameCount
    $clean.GpuFrameMs = [double]$clean.GpuMs["Frame"]
    $clean.FrameMs = [math]::Max($clean.CpuFrameMs, $clean.GpuFrameMs)
    $clean.BoundBy = if ($clean.CpuFrameMs -ge $clean.GpuFrameMs) { "CPU" } else { "GPU" }

    $result = $chosen.Result
    $result | Add-Member -NotePropertyName Clean -NotePropertyValue $clean
    $result | Add-Member -NotePropertyName Runs -NotePropertyValue $runResults.Count
    $result | Add-Member -NotePropertyName Label -NotePropertyValue $Label
    $result | Add-Member -NotePropertyName Commit -NotePropertyValue $commit
    $result | Add-Member -NotePropertyName UncommittedChanges -NotePropertyValue $isDirty
    $result | Add-Member -NotePropertyName MeasuredAt -NotePropertyValue (Get-Date).ToString("o")
    $result | Add-Member -NotePropertyName RunFrameMsMedians -NotePropertyValue @($runResults | ForEach-Object { $_.Result.FrameMs.Median })
    $result | Add-Member -NotePropertyName PicturesMatchAcrossRuns -NotePropertyValue $picturesMatch
    $result | ConvertTo-Json -Depth 10 | Set-Content -Path (Join-Path $benchDirectory "result.json") -Encoding utf8

    $medians = @($runResults | ForEach-Object { $_.Result.FrameMs.Median })
    $spread = 0.0
    if ($result.FrameMs.Median -gt 0) {
        $spread = (($medians | Measure-Object -Maximum).Maximum - ($medians | Measure-Object -Minimum).Minimum) / $result.FrameMs.Median * 100.0
    }

    $summary += [pscustomobject]@{
        Benchmark = $benchName
        Runs = $runResults.Count
        "Frame ms" = "{0:N3}" -f $clean.FrameMs
        "Bound by" = $clean.BoundBy
        "CPU ms" = "{0:N3}" -f $clean.CpuFrameMs
        "GPU ms" = "{0:N3}" -f $clean.GpuFrameMs
        "Raw frame ms" = "{0:N3}" -f $result.FrameMs.Median
        "Raw P99 ms" = "{0:N3}" -f $result.FrameMs.P99
        "Raw run spread" = "{0:N1} %" -f $spread
        "Same pictures" = $picturesMatch
    }
}

""
"Label $Label, $Configuration. Results in $labelDirectory"
$summary | Format-Table -AutoSize | Out-String -Width 200

if ($failed) { exit 1 }
exit 0
