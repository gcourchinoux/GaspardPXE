$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$directory = Join-Path $PSScriptRoot 'ipxe'
New-Item -ItemType Directory -Path $directory -Force | Out-Null

$files = @{
    'wimboot' = 'https://github.com/ipxe/wimboot/releases/latest/download/wimboot'
    'undionly.kpxe' = 'https://boot.ipxe.org/undionly.kpxe'
    'ipxe-i386.pxe' = 'https://boot.ipxe.org/i386-pcbios/ipxe.pxe'
    'snponly.efi' = 'https://boot.ipxe.org/x86_64-efi/snponly.efi'
}
foreach ($name in $files.Keys) {
    $destination = Join-Path $directory $name
    $temporary = "$destination.download"
    Invoke-WebRequest -UseBasicParsing -Uri $files[$name] -OutFile $temporary
    if ((Get-Item -LiteralPath $temporary).Length -eq 0) {
        throw "Empty iPXE download: $name"
    }
    Move-Item -LiteralPath $temporary -Destination $destination -Force
}
