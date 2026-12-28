param([switch]$VerifyOnly, [switch]$AvailableOnly, [string]$ProjectRoot=(Split-Path -Parent (Split-Path -Parent $PSScriptRoot)))
$ErrorActionPreference='Stop'
$entries=Get-Content -LiteralPath "$PSScriptRoot\manifest.json" -Raw | ConvertFrom-Json
$blocked=@()
if (Get-Process -Name GTAIV -ErrorAction SilentlyContinue) { $blocked+='client' }
foreach ($proc in Get-Process -Name FourMServer -ErrorAction SilentlyContinue) {
    if (!$proc.Path) { $blocked+=@('vkrp','core') }
    elseif ($proc.Path -like "$ProjectRoot\dist\FourM-VKRP-Server\*") { $blocked+='vkrp' }
    elseif ($proc.Path -like "$ProjectRoot\dist\*") { $blocked+='core' }
}
$pending=@()
foreach ($e in $entries) {
    $file=Join-Path $ProjectRoot $e.target
    $data=Join-Path $PSScriptRoot $e.payload
    if ((Get-FileHash -LiteralPath $data -Algorithm SHA256).Hash -ne $e.hash) { throw "Invalid payload $data" }
    $current=$null
    if (Test-Path -LiteralPath $file) { $current=(Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash }
    if ($current -eq $e.hash) { continue }
    if ($current -ne $e.original) { throw "File changed after staging: $file" }
    if ($VerifyOnly) { continue }
    if ($blocked -contains $e.group) {
        if (!$AvailableOnly) { throw "Close the running $($e.group) process before applying the update." }
        Write-Host "Pending $($e.target)"
        continue
    }
    if ($current) {
        $handle=[System.IO.File]::Open($file,'Open','ReadWrite','None')
        $handle.Dispose()
    }
    $pending+=$e
}
if ($VerifyOnly) { Write-Host "Validated $($entries.Count) files"; return }
if (!$pending.Count) { Write-Host "No additional files available to apply."; return }
$backup=Join-Path $PSScriptRoot ('backup-'+[guid]::NewGuid().ToString('N'))
foreach ($e in $pending) {
    if (!$e.original) { continue }
    $saved=Join-Path $backup $e.target
    [System.IO.Directory]::CreateDirectory((Split-Path -Parent $saved)) | Out-Null
    Copy-Item -LiteralPath (Join-Path $ProjectRoot $e.target) -Destination $saved
}
$started=@()
try {
    foreach ($e in $pending) {
        $file=Join-Path $ProjectRoot $e.target
        [System.IO.Directory]::CreateDirectory((Split-Path -Parent $file)) | Out-Null
        $started+=$e
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot $e.payload) -Destination $file -Force
        if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $e.hash) { throw "Copy verification failed: $file" }
    }
} catch {
    foreach ($e in $started) {
        $file=Join-Path $ProjectRoot $e.target
        if ($e.original) { Copy-Item -LiteralPath (Join-Path $backup $e.target) -Destination $file -Force }
        elseif (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file }
    }
    throw
}
Write-Host "Applied and verified $($pending.Count) files. Backup in $backup"
