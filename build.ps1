[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path

function Find-MingwTool {
    param(
        [Parameter(Mandatory = $true)][string]$Name,
        [Parameter(Mandatory = $true)][string[]]$Fallbacks
    )

    $command = Get-Command $Name -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($null -ne $command) {
        return $command.Source
    }
    foreach ($candidate in $Fallbacks) {
        if ($candidate -and (Test-Path -LiteralPath $candidate -PathType Leaf)) {
            return $candidate
        }
    }
    throw "Cannot find $Name. Install an x86_64-w64-mingw32 toolchain and add it to PATH."
}

Push-Location $root
try {
    $gcc = $null
    $windres = $null
    $configuredBin = $env:CMDTRAY_MINGW_BIN
    if (-not [string]::IsNullOrWhiteSpace($configuredBin)) {
        # An explicit toolchain directory takes precedence over PATH. This is
        # useful for portable toolchains installed in non-standard locations.
        $configuredBin = (Resolve-Path -LiteralPath $configuredBin -ErrorAction Stop).Path
        $gcc = Join-Path $configuredBin 'x86_64-w64-mingw32-gcc.exe'
        if (-not (Test-Path -LiteralPath $gcc -PathType Leaf)) {
            throw "CMDTRAY_MINGW_BIN is set, but x86_64-w64-mingw32-gcc.exe was not found in $configuredBin."
        }
        $gccDir = Split-Path -Parent $gcc
        foreach ($name in @('x86_64-w64-mingw32-windres.exe', 'windres.exe')) {
            $candidate = Join-Path $gccDir $name
            if (Test-Path -LiteralPath $candidate -PathType Leaf) {
                $windres = $candidate
                break
            }
        }
        if ($null -eq $windres) {
            throw "No windres.exe was found in CMDTRAY_MINGW_BIN ($configuredBin)."
        }
    } else {
        $gcc = Find-MingwTool -Name 'x86_64-w64-mingw32-gcc' -Fallbacks @(
            'C:\msys64\ucrt64\bin\x86_64-w64-mingw32-gcc.exe',
            'C:\msys64\mingw64\bin\x86_64-w64-mingw32-gcc.exe',
            'C:\mingw64\bin\x86_64-w64-mingw32-gcc.exe'
        )
        $gccDir = Split-Path -Parent $gcc
        $windres = Find-MingwTool -Name 'x86_64-w64-mingw32-windres' -Fallbacks @(
            (Join-Path $gccDir 'x86_64-w64-mingw32-windres.exe'),
            (Join-Path $gccDir 'windres.exe')
        )
    }

    $buildDir = Join-Path $root 'build'
    $distDir = Join-Path $root 'dist'
    New-Item -ItemType Directory -Force -Path $buildDir, $distDir | Out-Null

    $resourceObject = Join-Path $buildDir 'app_res.o'
    $output = Join-Path $distDir 'CmdTray.exe'

    Write-Host ("CC      {0}" -f $gcc)
    Write-Host ("WINDRES {0}" -f $windres)

    # windres launches the compiler as its resource preprocessor. Putting the
    # toolchain directory on PATH first also avoids quoting problems when the
    # MinGW installation path contains spaces (for example "Program Files").
    $env:PATH = "$gccDir;$env:PATH"

    # Some windres builds are installed under paths containing spaces and do
    # not quote their built-in preprocessor command. Spell out the preprocessor
    # using the PATH lookup above so resource compilation works from such paths.
    & $windres '--preprocessor=gcc.exe -E -xc -DRC_INVOKED' -I . 'app.rc' -O coff -o $resourceObject
    if ($LASTEXITCODE -ne 0) {
        throw "windres failed with exit code $LASTEXITCODE."
    }

    # The resulting executable uses -static and does not depend on libgcc DLLs.
    $gccArguments = @(
        '-std=c11', '-O2', '-Wall', '-Wextra', '-Wpedantic', '-Werror',
        '-finput-charset=UTF-8',
        '-DUNICODE', '-D_UNICODE', '-D_WIN32_WINNT=0x0A00',
        '-municode', '-mwindows', '-static', '-s',
        '-Wl,--dynamicbase,--nxcompat',
        '-o', $output,
        'main.c', $resourceObject,
        '-lcomctl32', '-lshell32', '-luser32', '-lgdi32', '-lole32', '-ladvapi32'
    )
    & $gcc @gccArguments
    if ($LASTEXITCODE -ne 0) {
        throw "gcc failed with exit code $LASTEXITCODE."
    }

    $artifact = Get-Item -LiteralPath $output
    $copyHelper = Join-Path $root 'copy-cmd-tray.cmd'
    if (Test-Path -LiteralPath $copyHelper -PathType Leaf) {
        Copy-Item -LiteralPath $copyHelper -Destination $distDir -Force
    }
    # A build folder may carry a Low mandatory label (common in restricted
    # automation workspaces). Windows then launches the EXE at low integrity,
    # where the shell refuses NIM_ADD for the notification icon. Give the
    # current user full control of the artifact and mark it Medium so the
    # tray works when the EXE is started normally. No elevation is required.
    $identity = [System.Security.Principal.WindowsIdentity]::GetCurrent().Name
    & icacls.exe $artifact.FullName /grant "${identity}:(F)" | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "Could not grant the current user control of the output file. Run build.cmd from a normal (non-restricted) terminal."
    }
    & icacls.exe $artifact.FullName /setintegritylevel Medium | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "Could not set the output integrity level to Medium. Run build.cmd from a normal (non-restricted) terminal."
    }

    $hash = Get-FileHash -LiteralPath $output -Algorithm SHA256
    Write-Host ("BUILT   {0} ({1:N0} bytes)" -f $artifact.FullName, $artifact.Length)
    Write-Host "LABEL   Medium integrity"
    Write-Host ("SHA256  {0}" -f $hash.Hash)
}
finally {
    Pop-Location
}
