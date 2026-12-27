$ErrorActionPreference = 'Stop'

$root = $PSScriptRoot
$runtimeFiles = @(
    'undionly.kpxe'
    'ipxe-i386.pxe'
    'snponly.efi'
    'wimboot'
    'winpe-client.exe'
    'pxelinux.0'
    'chain.c32'
)

foreach ($file in @('GaspardPXE.exe', 'LICENSE')) {
    $path = Join-Path $root $file
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required release file is missing: $file"
    }
}

foreach ($file in $runtimeFiles) {
    $path = Join-Path (Join-Path $root 'ipxe') $file
    if (!(Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path).Length -eq 0) {
        throw "Required runtime asset is missing or empty: ipxe\$file"
    }
}

$archivePath = Join-Path $root 'GaspardPXE.zip'
$stagingDirectory = Join-Path ([IO.Path]::GetTempPath()) ("GaspardPXE-dist-" + (New-Guid).ToString('N'))
$temporaryArchivePath = "$stagingDirectory.zip"

try {
    New-Item -ItemType Directory -Path $stagingDirectory | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $stagingDirectory 'ipxe') | Out-Null

    foreach ($file in @('GaspardPXE.exe', 'LICENSE')) {
        Copy-Item -LiteralPath (Join-Path $root $file) -Destination $stagingDirectory
    }
    foreach ($file in $runtimeFiles) {
        Copy-Item -LiteralPath (Join-Path (Join-Path $root 'ipxe') $file) `
            -Destination (Join-Path $stagingDirectory 'ipxe')
    }

    $helpFile = Join-Path $root 'GaspardPXE.chm'
    if (Test-Path -LiteralPath $helpFile -PathType Leaf) {
        Copy-Item -LiteralPath $helpFile -Destination $stagingDirectory
    }

    Compress-Archive -Path (Join-Path $stagingDirectory '*') -DestinationPath $temporaryArchivePath
    if (!(Test-Path -LiteralPath $temporaryArchivePath -PathType Leaf) -or (Get-Item -LiteralPath $temporaryArchivePath).Length -eq 0) {
        throw 'The release archive was not created.'
    }
    Move-Item -LiteralPath $temporaryArchivePath -Destination $archivePath -Force
    Write-Output "Created release archive: $archivePath"
}
finally {
    if (Test-Path -LiteralPath $stagingDirectory) {
        Remove-Item -LiteralPath $stagingDirectory -Recurse -Force
    }
    if (Test-Path -LiteralPath $temporaryArchivePath) {
        Remove-Item -LiteralPath $temporaryArchivePath -Force
    }
}
