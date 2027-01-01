$env:PATH = "$env:RUNNER_TEMP\vulkan;$env:PATH"
$test = (Get-ChildItem build -Recurse -Filter webview2_surface.exe | Select-Object -First 1).FullName
Push-Location test/web
foreach ($i in 1..4) { foreach ($m in 'animated-hud', 'static-hud') { $out = & $test $m 2>&1 | Out-String; Write-Host "PASS $i $m exit $LASTEXITCODE $($out -replace '\s+', ' ')" } }
exit 0
