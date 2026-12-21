# Configure, compile et teste depuis n'importe quel terminal PowerShell.
#   ./build.ps1                 Release et tests
#   ./build.ps1 -Preset debug
param(
    [ValidateSet('release', 'debug')] [string] $Preset = 'release',
    [switch] $SkipTests
)
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    if (-not (Get-Command cl -ErrorAction SilentlyContinue)) {
        $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
        $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if (-not $vs) { throw 'Outils C++ de Visual Studio introuvables.' }
        cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>&1 && set" | ForEach-Object {
            if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
        }
    }
    cmake --preset $Preset
    if ($LASTEXITCODE) { throw 'Échec de la configuration.' }
    cmake --build --preset $Preset
    if ($LASTEXITCODE) { throw 'Échec de la compilation.' }
    if (-not $SkipTests) {
        ctest --preset $Preset
        if ($LASTEXITCODE) { throw 'Échec des tests.' }
    }
} finally {
    Pop-Location
}
