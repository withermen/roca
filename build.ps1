param(
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force -Path "build" | Out-Null

if ($Clean) {
    Remove-Item -Force -ErrorAction SilentlyContinue "build\*.o", "build\roca.exe", "build\test_*.exe"
    Write-Host "Temizlendi."
    exit 0
}

$cflags = @("-std=c11", "-Wall", "-Wextra", "-O2", "-Iinclude")
$srcs = Get-ChildItem -Path "src" -Filter "*.c" | Sort-Object Name

$objs = @()
foreach ($s in $srcs) {
    $obj = "build\" + $s.BaseName + ".o"
    Write-Host "Derleniyor: $($s.Name)"
    & gcc @cflags -c $s.FullName -o $obj
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $objs += $obj
}

Write-Host "Baglaniyor: build\roca.exe"
& gcc @cflags @objs -o "build\roca.exe"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "Basarili: build\roca.exe"
