[CmdletBinding()]
param(
    [switch]$Quick,
    [switch]$UpdateBaselines
)

$ErrorActionPreference = 'Stop'

if ($Quick -and $UpdateBaselines)
{
    Write-Error 'Cannot combine -Quick and -UpdateBaselines.'
    exit 2
}

$RepoRoot = Split-Path -Parent $PSScriptRoot
$CurrentGate = 'initialization'

function Write-GatePass
{
    param([string]$Message)
    Write-Host "[PASS] $Message"
}

function Write-GateSkip
{
    param([string]$Message)
    Write-Host "[SKIP] $Message"
}

function Invoke-NativeChecked
{
    param(
        [string]$GateName,
        [scriptblock]$Command
    )

    $script:CurrentGate = $GateName
    $prevPref = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try
    {
        $global:LASTEXITCODE = 0
        & $Command
        $exitCode = $LASTEXITCODE
    }
    finally
    {
        $ErrorActionPreference = $prevPref
    }

    if ($null -ne $exitCode -and $exitCode -ne 0)
    {
        throw "Gate '$GateName' failed with exit code $exitCode."
    }
}

function Invoke-GuiChecked
{
    param(
        [string]$GateName,
        [string]$ExePath,
        [string]$ArgumentString
    )

    $script:CurrentGate = $GateName
    $proc = Start-Process -FilePath $ExePath -ArgumentList $ArgumentString -WorkingDirectory $RepoRoot -Wait -PassThru
    if ($null -eq $proc -or $proc.ExitCode -ne 0)
    {
        $code = if ($proc) { $proc.ExitCode } else { -1 }
        throw "Gate '$GateName' failed with exit code $code."
    }
}

function Enter-MsvcEnvironment
{
    $script:CurrentGate = 'msvc-environment'

    $hasCl = $null -ne (Get-Command 'cl.exe' -ErrorAction SilentlyContinue)
    if (-not $hasCl -or -not $env:VSCMD_VER)
    {
        $vcvarsCandidates = @(
            'D:\VS2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat',
            'C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat',
            'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat',
            'C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat',
            'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat'
        )

        $vcvarsPath = $vcvarsCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
        if (-not $vcvarsPath)
        {
            $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
            if (Test-Path -LiteralPath $vswhere)
            {
                $installPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
                if ($installPath)
                {
                    $candidate = Join-Path $installPath 'VC\Auxiliary\Build\vcvars64.bat'
                    if (Test-Path -LiteralPath $candidate)
                    {
                        $vcvarsPath = $candidate
                    }
                }
            }
        }

        if (-not $vcvarsPath)
        {
            throw 'Could not locate vcvars64.bat for MSVC build tools.'
        }

        $envDump = cmd /c "`"$vcvarsPath`" >nul && set"
        if ($LASTEXITCODE -ne 0)
        {
            throw "Failed to initialize MSVC environment via $vcvarsPath."
        }

        foreach ($line in $envDump)
        {
            if ($line -match '^(.*?)=(.*)$')
            {
                Set-Item -Path ("env:" + $matches[1]) -Value $matches[2]
            }
        }
    }

    foreach ($tool in @('cmake.exe', 'ninja.exe', 'cl.exe'))
    {
        if (-not (Get-Command $tool -ErrorAction SilentlyContinue))
        {
            throw "Required build tool '$tool' not found in PATH."
        }
    }

    Write-GatePass 'MSVC environment ready'
}

function Resolve-BuildArtifact
{
    param(
        [string]$PreferredRelPath,
        [string]$FileName
    )

    $preferred = Join-Path $RepoRoot $PreferredRelPath
    if (Test-Path -LiteralPath $preferred)
    {
        return $preferred
    }

    $buildDir = Join-Path $RepoRoot 'build'
    if (Test-Path -LiteralPath $buildDir)
    {
        $found = Get-ChildItem -Path $buildDir -Recurse -Filter $FileName -File -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found)
        {
            return $found.FullName
        }
    }

    throw "Built executable not found: $FileName (expected at $PreferredRelPath)"
}

function Invoke-WithAppDataBackup
{
    param([scriptblock]$Action)

    $appDataDir = Join-Path $env:APPDATA 'DSDMixer'
    $hadExisting = Test-Path -LiteralPath $appDataDir
    $backupDir = Join-Path $env:TEMP ("DSDMixer_ci_backup_" + [System.Guid]::NewGuid().ToString('N'))

    if ($hadExisting)
    {
        Copy-Item -LiteralPath $appDataDir -Destination $backupDir -Recurse -Force
    }

    try
    {
        & $Action
    }
    finally
    {
        if (Test-Path -LiteralPath $appDataDir)
        {
            Remove-Item -LiteralPath $appDataDir -Recurse -Force -ErrorAction SilentlyContinue
        }

        if ($hadExisting -and (Test-Path -LiteralPath $backupDir))
        {
            Copy-Item -LiteralPath $backupDir -Destination $appDataDir -Recurse -Force
            Remove-Item -LiteralPath $backupDir -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

function Compare-PngPixels
{
    param(
        [string]$BaselineFile,
        [string]$ActualFile
    )

    $baseHash = (Get-FileHash -LiteralPath $BaselineFile -Algorithm SHA256).Hash
    $actHash = (Get-FileHash -LiteralPath $ActualFile -Algorithm SHA256).Hash
    if ($baseHash -eq $actHash)
    {
        return $true
    }

    Add-Type -AssemblyName System.Drawing
    $bmpBase = $null
    $bmpAct = $null
    try
    {
        $bmpBase = New-Object System.Drawing.Bitmap($BaselineFile)
        $bmpAct = New-Object System.Drawing.Bitmap($ActualFile)

        if ($bmpBase.Width -ne $bmpAct.Width -or $bmpBase.Height -ne $bmpAct.Height)
        {
            Write-Host "  Mismatch dimensions: baseline $($bmpBase.Width)x$($bmpBase.Height) vs actual $($bmpAct.Width)x$($bmpAct.Height)"
            return $false
        }

        $rect = New-Object System.Drawing.Rectangle(0, 0, $bmpBase.Width, $bmpBase.Height)
        $fmt = [System.Drawing.Imaging.PixelFormat]::Format32bppArgb
        $dataBase = $bmpBase.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, $fmt)
        $dataAct = $bmpAct.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, $fmt)
        try
        {
            $byteCount = [Math]::Abs($dataBase.Stride) * $bmpBase.Height
            $bytesBase = New-Object byte[] $byteCount
            $bytesAct = New-Object byte[] $byteCount
            [System.Runtime.InteropServices.Marshal]::Copy($dataBase.Scan0, $bytesBase, 0, $byteCount)
            [System.Runtime.InteropServices.Marshal]::Copy($dataAct.Scan0, $bytesAct, 0, $byteCount)

            $diffBytes = 0
            for ($i = 0; $i -lt $byteCount; $i++)
            {
                if ($bytesBase[$i] -ne $bytesAct[$i])
                {
                    $diffBytes++
                }
            }

            if ($diffBytes -gt 0)
            {
                Write-Host "  Pixel mismatch: $diffBytes differing channel bytes out of $byteCount"
                return $false
            }

            return $true
        }
        finally
        {
            $bmpBase.UnlockBits($dataBase)
            $bmpAct.UnlockBits($dataAct)
        }
    }
    finally
    {
        if ($bmpBase) { $bmpBase.Dispose() }
        if ($bmpAct) { $bmpAct.Dispose() }
    }
}

function Invoke-SnapshotGate
{
    param([string]$AppExe)

    $script:CurrentGate = 'snapshot-gallery'
    $baselineRoot = Join-Path $RepoRoot 'Tests\ui-baselines'

    if ($UpdateBaselines)
    {
        $targetDirRel = 'Tests\ui-baselines\v1.2'
        $targetDir = Join-Path $RepoRoot $targetDirRel
        $stagingRel = 'build\snapshot-update-staging'
        $stagingDir = Join-Path $RepoRoot $stagingRel
        if (Test-Path -LiteralPath $stagingDir)
        {
            Remove-Item -LiteralPath $stagingDir -Recurse -Force
        }
        New-Item -ItemType Directory -Path $stagingDir -Force | Out-Null

        Invoke-WithAppDataBackup {
            Invoke-GuiChecked -GateName 'snapshot-update' -ExePath $AppExe -ArgumentString "--snapshot=`"$stagingRel`""
        }

        $generated = @(Get-ChildItem -Path $stagingDir -Recurse -Filter '*.png' -File)
        if ($generated.Count -eq 0)
        {
            throw "Snapshot update produced 0 PNG files in $stagingRel."
        }

        if (Test-Path -LiteralPath $targetDir)
        {
            Remove-Item -LiteralPath $targetDir -Recurse -Force
        }
        New-Item -ItemType Directory -Path $targetDir -Force | Out-Null
        Copy-Item -Path (Join-Path $stagingDir '*') -Destination $targetDir -Recurse -Force
        Remove-Item -LiteralPath $stagingDir -Recurse -Force

        Write-GatePass "Snapshot baselines updated in $targetDirRel ($($generated.Count) PNGs)"
        return
    }

    $baselineFiles = @()
    if (Test-Path -LiteralPath $baselineRoot)
    {
        $baselineFiles = @(Get-ChildItem -Path $baselineRoot -Recurse -Filter '*.png' -File)
    }

    if ($baselineFiles.Count -eq 0)
    {
        Write-GateSkip 'Snapshot gallery comparison (no baseline PNGs in Tests\ui-baselines yet; added in M0-03)'
        return
    }

    if ($Quick)
    {
        Write-GateSkip 'Snapshot gallery comparison (-Quick)'
        return
    }

    $activeBaselineDir = Join-Path $baselineRoot 'v1.2'
    if (-not (Test-Path -LiteralPath $activeBaselineDir))
    {
        $activeBaselineDir = $baselineRoot
    }
    $activeBaselines = @(Get-ChildItem -Path $activeBaselineDir -Recurse -Filter '*.png' -File)

    $actualRel = 'build\snapshot-check'
    $actualDir = Join-Path $RepoRoot $actualRel
    if (Test-Path -LiteralPath $actualDir)
    {
        Remove-Item -LiteralPath $actualDir -Recurse -Force
    }
    New-Item -ItemType Directory -Path $actualDir -Force | Out-Null

    Invoke-WithAppDataBackup {
        Invoke-GuiChecked -GateName 'snapshot-gallery' -ExePath $AppExe -ArgumentString "--snapshot=`"$actualRel`""
    }

    $mismatches = New-Object System.Collections.Generic.List[string]
    foreach ($baseFile in $activeBaselines)
    {
        $relPath = $baseFile.FullName.Substring($activeBaselineDir.Length).TrimStart('\', '/')
        $actualFile = Join-Path $actualDir $relPath
        if (-not (Test-Path -LiteralPath $actualFile))
        {
            $mismatches.Add("Missing snapshot: $relPath")
            continue
        }

        if (-not (Compare-PngPixels -BaselineFile $baseFile.FullName -ActualFile $actualFile))
        {
            $mismatches.Add("Visual diff: $relPath")
        }
    }

    if ($mismatches.Count -gt 0)
    {
        foreach ($m in $mismatches)
        {
            Write-Host "  [DIFF] $m"
        }
        throw "Snapshot baseline comparison failed ($($mismatches.Count) mismatch(es))."
    }

    Write-GatePass "Snapshot gallery matches baselines ($($activeBaselines.Count) PNGs)"
}

function Invoke-NoEmojiGrepGate
{
    $script:CurrentGate = 'grep-no-emoji'

    # Matches surrogate-pair emoji (U+1F000+), variation selectors (FE0F), ZWJ (200D),
    # emoji technical symbols, Misc Symbols (2600..26FF), and Dingbats (2700..27BF except U+2715 legacy comment).
    $emojiPattern = '[\uD800-\uDBFF][\uDC00-\uDFFF]|\uFE0F|\u200D|[\u231A-\u231B\u23E9-\u23FA]|[\u2600-\u26FF]|[\u2700-\u2714\u2716-\u27BF]'
    $extensions = @('.h', '.hpp', '.c', '.cpp', '.rs', '.toml', '.md', '.ps1', '.js', '.ts', '.css', '.html', '.py', '.json', '.txt', '.bat')

    # WebClient/ is added to scanRoots in M5-15 once v2 tokens replace its legacy v1.2 glyphs.
    $scanRoots = @('Source', 'Tests', 'tools', 'ui', 'docs')
    $filesToScan = New-Object System.Collections.Generic.List[System.IO.FileInfo]

    foreach ($relRoot in $scanRoots)
    {
        $fullRoot = Join-Path $RepoRoot $relRoot
        if (-not (Test-Path -LiteralPath $fullRoot))
        {
            continue
        }

        $items = Get-ChildItem -Path $fullRoot -Recurse -File -ErrorAction SilentlyContinue
        foreach ($item in $items)
        {
            $rel = $item.FullName.Substring($RepoRoot.Length).TrimStart('\', '/').Replace('\', '/')
            if ($rel -like 'docs/proposals/*' -or $rel -like 'docs/reference/_external/*' -or $rel -like 'ui/target/*')
            {
                continue
            }
            if ($extensions -contains $item.Extension.ToLowerInvariant())
            {
                $filesToScan.Add($item)
            }
        }
    }

    foreach ($rootFile in @('AGENTS.md', 'TASKS.md', 'README.md', 'CMakeLists.txt'))
    {
        $fullPath = Join-Path $RepoRoot $rootFile
        if (Test-Path -LiteralPath $fullPath)
        {
            $filesToScan.Add((Get-Item -LiteralPath $fullPath))
        }
    }

    $hits = New-Object System.Collections.Generic.List[string]
    foreach ($file in $filesToScan)
    {
        $lines = [System.IO.File]::ReadAllLines($file.FullName, [System.Text.Encoding]::UTF8)
        for ($i = 0; $i -lt $lines.Count; $i++)
        {
            if ($lines[$i] -match $emojiPattern)
            {
                $rel = $file.FullName.Substring($RepoRoot.Length).TrimStart('\', '/')
                $hits.Add("${rel}:$($i + 1)")
            }
        }
    }

    if ($hits.Count -gt 0)
    {
        foreach ($h in $hits)
        {
            Write-Host "  [EMOJI] $h"
        }
        throw "Emoji or pictograph found in $($hits.Count) location(s) (AGENTS R-10)."
    }

    Write-GatePass "Grep gate no-emoji ($($filesToScan.Count) files checked)"
}

function Invoke-Gui1ColorGate
{
    $script:CurrentGate = 'grep-g-ui-1'

    $cppTokensPath = Join-Path $RepoRoot 'Source\UI\DSDTokens.h'
    $rustTokensPath = Join-Path $RepoRoot 'ui\dsd-tokens\tokens.toml'

    if (-not (Test-Path -LiteralPath $cppTokensPath) -and -not (Test-Path -LiteralPath $rustTokensPath))
    {
        Write-GateSkip 'G-UI-1 colour literal gate (activates at M5-01 when token source lands)'
        return
    }

    $hits = New-Object System.Collections.Generic.List[string]

    if (Test-Path -LiteralPath $cppTokensPath)
    {
        $cppFrozenAllow = @(
            'Source/UI/DSDTokens.h',
            'Source/UI/ChannelStrip.h',
            'Source/UI/ChannelStrip.cpp',
            'Source/UI/DSDLookAndFeel.h',
            'Source/UI/DSDLookAndFeel.cpp',
            'Source/UI/FaderComponent.h',
            'Source/UI/FaderComponent.cpp',
            'Source/UI/MeterComponent.h',
            'Source/UI/MeterComponent.cpp',
            'Source/UI/DSDKnob.h',
            'Source/UI/DSDKnob.cpp',
            'Source/UI/DSDConsoleButton.h',
            'Source/UI/DSDConsoleButton.cpp',
            'Source/UI/OutputBayStrip.h',
            'Source/UI/OutputBayStrip.cpp'
        )
        $cppDir = Join-Path $RepoRoot 'Source'
        $cppFiles = Get-ChildItem -Path $cppDir -Recurse -File | Where-Object { $_.Extension -in @('.h', '.hpp', '.cpp') }
        foreach ($f in $cppFiles)
        {
            $rel = $f.FullName.Substring($RepoRoot.Length).TrimStart('\', '/').Replace('\', '/')
            if ($cppFrozenAllow -contains $rel)
            {
                continue
            }
            $lines = [System.IO.File]::ReadAllLines($f.FullName, [System.Text.Encoding]::UTF8)
            for ($i = 0; $i -lt $lines.Count; $i++)
            {
                if ($lines[$i] -match 'Colour\s*\(\s*0x|Colours::')
                {
                    $hits.Add("${rel}:$($i + 1)")
                }
            }
        }
    }

    if (Test-Path -LiteralPath $rustTokensPath)
    {
        $rustDir = Join-Path $RepoRoot 'ui'
        $rustFiles = Get-ChildItem -Path $rustDir -Recurse -File | Where-Object { $_.Extension -eq '.rs' }
        foreach ($f in $rustFiles)
        {
            $rel = $f.FullName.Substring($RepoRoot.Length).TrimStart('\', '/').Replace('\', '/')
            if ($rel -like 'ui/target/*' -or $rel -like 'ui/dsd-tokens/*' -or $rel -like 'ui/dsd-widgets/src/strip*')
            {
                continue
            }
            $lines = [System.IO.File]::ReadAllLines($f.FullName, [System.Text.Encoding]::UTF8)
            for ($i = 0; $i -lt $lines.Count; $i++)
            {
                if ($lines[$i] -match 'Color::rgb|Color::rgba|\brgba?\s*\(|"#[0-9A-Fa-f]{6}([0-9A-Fa-f]{2})?"')
                {
                    $hits.Add("${rel}:$($i + 1)")
                }
            }
        }
    }

    if ($hits.Count -gt 0)
    {
        foreach ($h in $hits)
        {
            Write-Host "  [COLOR] $h"
        }
        throw "G-UI-1 colour literal found outside token/frozen strip files ($($hits.Count) hit(s))."
    }

    Write-GatePass 'Grep gate G-UI-1 (no stray colour literals)'
}

function Invoke-RustUiGate
{
    $cargoToml = Join-Path $RepoRoot 'ui\Cargo.toml'
    if (-not (Test-Path -LiteralPath $cargoToml))
    {
        Write-GateSkip 'Rust UI checks (ui\Cargo.toml not created yet; M5-01)'
        return
    }

    Invoke-NativeChecked -GateName 'tokens-sync' -Command {
        & (Join-Path $PSScriptRoot 'generate_tokens.ps1') -Check
    }

    Invoke-NativeChecked -GateName 'rust-fmt' -Command {
        cargo fmt --manifest-path $cargoToml --all -- --check
    }
    Invoke-NativeChecked -GateName 'rust-clippy' -Command {
        cargo clippy --manifest-path $cargoToml --all-targets -- -D warnings
    }
    Invoke-NativeChecked -GateName 'rust-test' -Command {
        cargo test --manifest-path $cargoToml
    }

    $denyToml = Join-Path $RepoRoot 'ui\deny.toml'
    if (Test-Path -LiteralPath $denyToml)
    {
        Invoke-NativeChecked -GateName 'rust-deny' -Command {
            cargo deny --manifest-path $cargoToml check licenses
        }
    }

    if (-not $Quick)
    {
        Invoke-NativeChecked -GateName 'rust-build-release' -Command {
            cargo build --release --manifest-path $cargoToml
        }
    }

    Write-GatePass 'Rust UI gates passed'
}

Push-Location $RepoRoot
try
{
    Enter-MsvcEnvironment

    $script:CurrentGate = 'juce-check'
    if (-not (Test-Path -LiteralPath (Join-Path $RepoRoot 'JUCE\CMakeLists.txt')))
    {
        throw 'JUCE\CMakeLists.txt is missing. In a git worktree create a junction: mklink /J <worktree>\JUCE D:\Project\DSD-mixer\JUCE'
    }

    if (-not $Quick -or -not (Test-Path -LiteralPath (Join-Path $RepoRoot 'build\build.ninja')))
    {
        Invoke-NativeChecked -GateName 'cmake-configure' -Command {
            cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
        }
        Write-GatePass 'CMake configure (Release, Ninja)'
    }
    else
    {
        Write-GateSkip 'CMake reconfigure (-Quick)'
    }

    Invoke-NativeChecked -GateName 'cmake-build' -Command {
        cmake --build build --target all
    }
    Write-GatePass 'CMake Release build (all)'

    $audioTestsExe = Resolve-BuildArtifact -PreferredRelPath 'build\AudioEngineTests.exe' -FileName 'AudioEngineTests.exe'
    $controlTestsExe = Resolve-BuildArtifact -PreferredRelPath 'build\ControlProtocolTests.exe' -FileName 'ControlProtocolTests.exe'
    $uiTestsExe = Resolve-BuildArtifact -PreferredRelPath 'build\UITests.exe' -FileName 'UITests.exe'
    $appExe = Resolve-BuildArtifact -PreferredRelPath 'build\DSDMixer_artefacts\Release\DSD Mixer.exe' -FileName 'DSD Mixer.exe'

    Invoke-NativeChecked -GateName 'AudioEngineTests' -Command {
        & $audioTestsExe
    }
    Write-GatePass 'AudioEngineTests'

    Invoke-NativeChecked -GateName 'ControlProtocolTests' -Command {
        & $controlTestsExe
    }
    Write-GatePass 'ControlProtocolTests'

    Invoke-WithAppDataBackup {
        Invoke-NativeChecked -GateName 'UITests' -Command {
            & $uiTestsExe
        }
    }
    Write-GatePass 'UITests'

    if (-not $Quick)
    {
        Invoke-WithAppDataBackup {
            Invoke-GuiChecked -GateName 'smoke-quit-after-6' -ExePath $appExe -ArgumentString '--quit-after=6'
        }
        Write-GatePass 'DSD Mixer.exe --quit-after=6'
    }
    else
    {
        Write-GateSkip 'DSD Mixer.exe --quit-after=6 (-Quick)'
    }

    Invoke-SnapshotGate -AppExe $appExe
    Invoke-RustUiGate
    Invoke-NoEmojiGrepGate
    Invoke-Gui1ColorGate

    Write-Host ''
    Write-Host 'ALL GATES PASSED'
    exit 0
}
catch
{
    Write-Host ''
    Write-Host "[FAIL] FAILING GATE: $CurrentGate"
    Write-Host "[FAIL] $($_.Exception.Message)"
    exit 1
}
finally
{
    Pop-Location
}
