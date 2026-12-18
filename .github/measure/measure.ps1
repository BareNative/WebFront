# One run of .github/workflows/MeasureBuildCost.yml: VARIANT is o2, od or o2-nounity; results go to out/.
$ErrorActionPreference = 'Continue'
$PSNativeCommandUseErrorActionPreference = $false
$variant = $env:VARIANT
New-Item -ItemType Directory -Force out | Out-Null
$summary = [ordered]@{ variant = $variant; image = $env:ImageVersion; cpus = [Environment]::ProcessorCount }
$summary.cl = ((cl 2>&1) | Select-Object -First 1 | Out-String).Trim()

$options = @('-S', '.', '-B', 'build', '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DWEBFRONT_EMBED_CEF=OFF',
    '-DWEBFRONT_ENABLE_TESTING=ON', '-DENABLE_CACHE=OFF', '-DCMAKE_CXX_SCAN_FOR_MODULES=OFF',
    '-DWEBFRONT_TEST_UNIT_SHARDS=4', '-DWEBFRONT_TEST_REPRODUCIBILITY=OFF', '-DWEBFRONT_BUILD_EXAMPLES=OFF',
    '-DWEBFRONT_MSVC_ANALYZE=OFF', '-DWEBFRONT_EMBED_WEBVIEW2=ON', '-DWEBFRONT_ENABLE_NATIVE_RENDERING=ON',
    '-DWEBFRONT_WEBTEST_FRONTEND=WebView2', '-DWEBFRONT_VIDEO_NVENC=ON', '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON')
if ($variant -eq 'o2-nounity') {
    # No compiler cache, and /Bt+ reports the front-end (c1xx) and back-end (c2) time of every unit.
    $options += '-DWEBFRONT_TEST_UNITY_BATCH=0'
} else {
    $options += @('-DWEBFRONT_TEST_UNITY_BATCH=4', '-DCMAKE_CXX_COMPILER_LAUNCHER=sccache')
}
if ($variant -eq 'od') { $options += '-DCMAKE_CXX_FLAGS_RELEASE=/Od /Ob0 /DNDEBUG /wd4702', '-DWEBFRONT_WEBTEST_OPTIMIZE=ON' }
cmake @options 2>&1 | Tee-Object out/configure.log
if ($LASTEXITCODE -ne 0) { throw 'configure failed' }

function Invoke-Build($name) {
    if ($variant -ne 'o2-nounity') { sccache --zero-stats | Out-Null }
    Remove-Item build/.ninja_log -ErrorAction SilentlyContinue
    $watch = [Diagnostics.Stopwatch]::StartNew()
    cmake --build build --parallel 4 2>&1 | Out-File "out/build-$name.log" -Encoding utf8
    $code = $LASTEXITCODE
    $summary["build_${name}_seconds"] = [math]::Round($watch.Elapsed.TotalSeconds, 1)
    $summary["build_${name}_exit"] = $code
    Copy-Item build/.ninja_log "out/ninja-$name.log" -ErrorAction SilentlyContinue
    if ($variant -ne 'o2-nounity') { sccache --show-stats | Out-File "out/sccache-$name.txt" -Encoding utf8 }
    Write-Host "$name : $($summary["build_${name}_seconds"]) s, exit $code"
}

if ($variant -eq 'o2-nounity') { $env:CL = '/Bt+' }
Invoke-Build 'cold'
Remove-Item Env:CL -ErrorAction SilentlyContinue

function Get-Bytes($filter) { (Get-ChildItem build -Recurse -File -Filter $filter | Measure-Object Length -Sum).Sum }
$summary.obj_bytes = Get-Bytes '*.obj'
$summary.exe_bytes = Get-Bytes '*.exe'

if ($variant -eq 'o2-nounity') {
    # What dominates in the heaviest units: recompile each alone with /d1reportTime.
    $commands = Get-Content build/compile_commands.json -Raw | ConvertFrom-Json
    $entries = Get-Content out/ninja-cold.log | Where-Object { $_ -notmatch '^#' } | ForEach-Object {
        $f = $_ -split "`t"
        if ($f[3] -like '*.obj') { [pscustomobject]@{ Output = $f[3]; Ms = [int]$f[1] - [int]$f[0] } }
    } | Sort-Object Ms -Descending | Select-Object -First 15
    $rank = 0
    foreach ($entry in $entries) {
        $rank++
        $match = $commands | Where-Object { ($_.output -replace '\\', '/').EndsWith(($entry.Output -replace '\\', '/')) } | Select-Object -First 1
        if (-not $match) { continue }
        Push-Location $match.directory
        $watch = [Diagnostics.Stopwatch]::StartNew()
        $text = cmd /d /c "$($match.command) /d1reportTime /Bt+" 2>&1
        $seconds = [math]::Round($watch.Elapsed.TotalSeconds, 1)
        Pop-Location
        @("unit=$($entry.Output)", "alone_seconds=$seconds") + $text | Out-File ("out/report-{0:d2}.log" -f $rank) -Encoding utf8
    }
} else {
    Copy-Item -Recurse $env:SCCACHE_DIR out/_unused -ErrorAction SilentlyContinue
    $summary.sccache_bytes = (Get-ChildItem out/_unused -Recurse -File | Measure-Object Length -Sum).Sum
    Remove-Item out/_unused -Recurse -Force -ErrorAction SilentlyContinue

    cmake --build build --target clean | Out-Null
    Invoke-Build 'warm'

    Add-Content include/webfront/WebFront.hpp "`nnamespace webfront { inline constexpr int ciMeasureProbe = 0; }"
    Invoke-Build 'header'
    git checkout -- include/webfront/WebFront.hpp
    Invoke-Build 'restore'

    function Invoke-Tests($name, [string[]]$arguments) {
        $watch = [Diagnostics.Stopwatch]::StartNew()
        ctest --test-dir build -C Release @arguments --parallel 4 --output-on-failure --no-tests=error --output-junit "$PWD/out/junit-$name.xml" 2>&1 |
            Out-File "out/ctest-$name.log" -Encoding utf8
        $summary["test_${name}_exit"] = $LASTEXITCODE
        $summary["test_${name}_seconds"] = [math]::Round($watch.Elapsed.TotalSeconds, 1)
        Write-Host "tests $name : $($summary["test_${name}_seconds"]) s, exit $($summary["test_${name}_exit"])"
    }
    Invoke-Tests 'fast' @('-L', 'fast', '-LE', 'configuration')
    Invoke-Tests 'standard' @('-LE', '^(portability|fast|configuration)$')
}
$summary | ConvertTo-Json | Tee-Object out/summary.json
# The artifacts are uploaded in every case; a build or a test that failed makes the run fail, so that its times are not
# read as those of a complete build.
$failed = @($summary.Keys | Where-Object { $_ -like '*_exit' -and $summary[$_] -ne 0 })
if ($failed) { Write-Host "Failed: $($failed -join ', ')"; exit 1 }
exit 0
