# ==============================================================================
# Clean-Room Windows x64 Portable Packager for X-Men vs. Street Fighter: Hyper Reborn
# Spec 015 - Phase 3
#
# Usage (PowerShell on Windows x64 with MinGW64 or MSVC + CMake + Python):
#   .\packaging\build_windows_portable.ps1
#
# Output:
#   dist\XMVSF-Hyper-Reborn-win64-portable\
#   dist\XMVSF-Hyper-Reborn-win64-portable.zip
# ==============================================================================
$ErrorActionPreference = "Stop"

$RootDir     = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$AppVersion  = (Get-Content (Join-Path $RootDir "VERSION") -TotalCount 1).Trim()
$BuildDir    = Join-Path $RootDir "build-win64"
$DistDir     = Join-Path $RootDir "dist"
$StageDir    = Join-Path $DistDir "XMVSF-Hyper-Reborn-v$AppVersion-win64-portable"
$OutZip      = Join-Path $DistDir "XMVSF-Hyper-Reborn-v$AppVersion-win64-portable.zip"

Write-Host "=== Building X-Men vs. Street Fighter: Hyper Reborn v$AppVersion (Windows Portable) ==="

Write-Host "=== [1/5] Building Clean-Room C++20 Windows binaries (-DXMVSF_ENABLE_RECOMP=OFF) ==="
$GenArgs = @()
if (Get-Command ninja -ErrorAction SilentlyContinue) {
    $GenArgs = @("-G", "Ninja")
}
$PrefixArgs = @()
if ($env:MSYS2_MINGW_BIN -and (Test-Path $env:MSYS2_MINGW_BIN)) {
    $MingwRoot = (Resolve-Path (Join-Path $env:MSYS2_MINGW_BIN "..")).Path
    $PrefixArgs = @("-DCMAKE_PREFIX_PATH=$MingwRoot")
}
cmake -S $RootDir -B $BuildDir @GenArgs @PrefixArgs `
    -DCMAKE_BUILD_TYPE=Release `
    -DXMVSF_ENABLE_RECOMP=OFF `
    -DBUILD_TESTING=OFF
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }

cmake --build $BuildDir --config Release --target xmvsf_extract xmvsf_recomp xmvsf_runtime
if ($LASTEXITCODE -ne 0) { throw "CMake build failed ($LASTEXITCODE)" }

Write-Host "=== [2/5] Staging Portable Folder ==="
if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
New-Item -ItemType Directory -Force -Path $StageDir | Out-Null

function Copy-BuiltExe([string]$Name) {
    $candidates = @(
        (Join-Path $BuildDir "$Name.exe"),
        (Join-Path $BuildDir "Release\$Name.exe")
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) {
            Copy-Item $c -Destination $StageDir -Force
            return
        }
    }
    throw "Missing built executable: $Name.exe"
}

Copy-BuiltExe "xmvsf_extract"
Copy-BuiltExe "xmvsf_recomp"
Copy-BuiltExe "xmvsf_runtime"
Copy-Item (Join-Path $RootDir "VERSION") -Destination $StageDir -Force

# Copy SDL2.dll (+ SDL3.dll for MSYS2 sdl2-compat) and ALL transitive MinGW runtime DLLs
$DllSearchDirs = @(
    $BuildDir,
    (Join-Path $BuildDir "Release"),
    $env:MSYS2_MINGW_BIN,
    "C:\msys64\mingw64\bin"
) + ($env:PATH -split ";")

function Find-DllInSearchDirs([string]$DllName) {
    foreach ($dir in $DllSearchDirs) {
        if ([string]::IsNullOrWhiteSpace($dir)) { continue }
        $candidate = Join-Path $dir $DllName
        if (Test-Path $candidate) { return $candidate }
    }
    return $null
}

$SeedDlls = @("SDL2.dll", "SDL3.dll", "libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll")
$Queued   = New-Object System.Collections.Generic.Queue[string]
$Visited  = New-Object System.Collections.Generic.HashSet[string] ([System.StringComparer]::OrdinalIgnoreCase)

foreach ($exe in @("xmvsf_extract.exe", "xmvsf_recomp.exe", "xmvsf_runtime.exe")) {
    $p = Join-Path $StageDir $exe
    if (Test-Path $p) {
        $Queued.Enqueue($p)
        [void]$Visited.Add($exe)
    }
}
foreach ($dll in $SeedDlls) {
    $src = Find-DllInSearchDirs $dll
    if ($src) {
        $dst = Join-Path $StageDir $dll
        Copy-Item $src -Destination $dst -Force
        Write-Host "Bundled DLL: $src"
        if ($Visited.Add($dll)) { $Queued.Enqueue($dst) }
    }
}

# Recursively resolve transitive MinGW64 DLL dependencies via objdump -p
$Objdump = Get-Command objdump -ErrorAction SilentlyContinue
if ($Objdump) {
    $MingwOnlyDirs = @($env:MSYS2_MINGW_BIN, "C:\msys64\mingw64\bin") | Where-Object { -not [string]::IsNullOrWhiteSpace($_) -and (Test-Path $_) }
    while ($Queued.Count -gt 0) {
        $binPath = $Queued.Dequeue()
        $outLines = & $Objdump.Source -p $binPath 2>$null
        foreach ($line in $outLines) {
            if ($line -match '^\s*DLL Name:\s*(\S+\.dll)\s*$') {
                $depName = $Matches[1]
                if ($Visited.Contains($depName)) { continue }
                foreach ($mdir in $MingwOnlyDirs) {
                    $depSrc = Join-Path $mdir $depName
                    if (Test-Path $depSrc) {
                        $depDst = Join-Path $StageDir $depName
                        Copy-Item $depSrc -Destination $depDst -Force
                        Write-Host "Bundled transitive DLL: $depSrc (from $(Split-Path -Leaf $binPath))"
                        [void]$Visited.Add($depName)
                        $Queued.Enqueue($depDst)
                        break
                    }
                }
            }
        }
    }
}

$StagedSdl2 = Join-Path $StageDir "SDL2.dll"
$StagedSdl3 = Join-Path $StageDir "SDL3.dll"
if (-not (Test-Path $StagedSdl2)) {
    throw "Missing required runtime DLL: SDL2.dll was not found in DLL search paths."
}
$Sdl2Bytes = [System.IO.File]::ReadAllBytes($StagedSdl2)
$Sdl2Ascii = [System.Text.Encoding]::ASCII.GetString($Sdl2Bytes)
if ($Sdl2Ascii.Contains("SDL3.dll") -and -not (Test-Path $StagedSdl3)) {
    throw "Bundled SDL2.dll uses sdl2-compat (references SDL3.dll), but SDL3.dll was not found!"
}

# Verify standalone LoadLibrary of SDL3.dll & SDL2.dll with MSYS2 stripped from PATH
$OrigPath = $env:PATH
try {
    $CleanPathParts = ($OrigPath -split ";") | Where-Object { $_ -and ($_ -notmatch 'msys64|mingw64') }
    $env:PATH = ($CleanPathParts -join ";")
    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class DllProbe {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool SetDllDirectory(string lpPathName);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr LoadLibrary(string lpFileName);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool FreeLibrary(IntPtr hModule);
}
"@ -ErrorAction SilentlyContinue
    [void][DllProbe]::SetDllDirectory($StageDir)
    foreach ($probeDll in @($StagedSdl3, $StagedSdl2)) {
        if (-not (Test-Path $probeDll)) { continue }
        $h = [DllProbe]::LoadLibrary($probeDll)
        if ($h -eq [IntPtr]::Zero) {
            $err = [System.Runtime.InteropServices.Marshal]::GetLastWin32Error()
            throw "Standalone LoadLibrary FAILED for $probeDll (Win32 error $err) - missing transitive DLL!"
        }
        [void][DllProbe]::FreeLibrary($h)
        Write-Host "[PASS] Standalone LoadLibrary OK: $(Split-Path -Leaf $probeDll)"
    }
} finally {
    $env:PATH = $OrigPath
}

Write-Host "=== [3/5] Freezing Standalone Portable xmvsf_launcher.exe (PyInstaller) ==="
$PyiWork = Join-Path $BuildDir "pyinstaller_work"
$LauncherScript = Join-Path $RootDir "tools\xmvsf_launcher.py"
python -m PyInstaller `
    --onefile `
    --windowed `
    --clean `
    --name xmvsf_launcher `
    --collect-all customtkinter `
    --distpath $StageDir `
    --workpath $PyiWork `
    --specpath $PyiWork `
    $LauncherScript
if ($LASTEXITCODE -ne 0) { throw "PyInstaller failed ($LASTEXITCODE)" }

@"
X-Men vs. Street Fighter: Hyper Reborn v$AppVersion (ALPHA - Windows Portable)
==============================================================================
NOTE: This is an early ALPHA build for testing and community bug reports.
Please report any issues via the "Reportar Bug (GitHub)" button in the launcher!

1. Double-click xmvsf_launcher.exe (no installation or registry changes needed).
2. Click "Arquivo .ZIP" or "Pasta ROM" and select your legally dumped CPS-2
   Euro 961004 ROM (with xmvsf.key included).
3. Click "Preparar ROM", choose your mode (3v3 MvC2 / 2v2 Arcade, Air Dash),
   and click "JOGAR (PLAY)".
4. User data and configs are stored portably in .\extracted\ beside the .exe.
"@ | Set-Content -Path (Join-Path $StageDir "README_PORTABLE.txt") -Encoding UTF8

Write-Host "=== [4/5] Clean-Room Audit ==="
$Forbidden = Get-ChildItem -Path $StageDir -Recurse -File | Where-Object {
    $_.Extension -eq ".key" -or
    $_.Name -in @("rom_data.bin", "gfx_4bpp.bin") -or
    $_.Name -like "xvs.*" -or
    $_.Name -like "xvse.*"
}
if ($Forbidden) {
    throw "Clean-Room audit FAILED: proprietary files found in $StageDir!"
}
Write-Host "[PASS] Portable folder is 100% Clean-Room."

Write-Host "=== [5/5] Creating Portable ZIP ==="
if (Test-Path $OutZip) { Remove-Item -Force $OutZip }
Compress-Archive -Path (Join-Path $StageDir "*") -DestinationPath $OutZip
Write-Host "[DONE] Created $OutZip"
