param([int]$Load)
Write-Host "LOAD $Load, processors $([Environment]::ProcessorCount)"
$burners = 1..$Load | Where-Object { $Load -gt 0 } | ForEach-Object { Start-Process pwsh -ArgumentList '-NoProfile', '-Command', 'while ($true) { }' -PassThru -WindowStyle Hidden }
$end = (Get-Date).AddMinutes(25); $pass = 0
Push-Location test/web
while ((Get-Date) -lt $end) {
  $pass++
  $out = & ../../build/test/web/webview2_surface.exe animated-hud 2>&1 | Out-String
  Write-Host "PASS $pass load $Load exit $LASTEXITCODE $($out -replace '\s+', ' ')"
}
Pop-Location
$burners | Stop-Process -Force -ErrorAction SilentlyContinue
exit 0
