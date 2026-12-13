[CmdletBinding()]
param(
    [switch]$Check
)

$ErrorActionPreference = 'Stop'
$RepoRoot = Split-Path -Parent $PSScriptRoot
$TokensTomlPath = Join-Path $RepoRoot 'ui\dsd-tokens\tokens.toml'
$HeaderOutPath = Join-Path $RepoRoot 'Source\UI\DSDTokens.h'
$CssOutPath    = Join-Path $RepoRoot 'WebClient\tokens.css'

if (-not (Test-Path -LiteralPath $TokensTomlPath))
{
    throw "Missing token source: $TokensTomlPath"
}

function Convert-HexToArgbLiteral
{
    param([string]$Hex)
    $clean = $Hex.Trim().Trim('"').TrimStart('#').ToUpperInvariant()
    if ($clean.Length -eq 6)
    {
        return "0xFF$clean" + 'u'
    }
    elseif ($clean.Length -eq 8)
    {
        return "0x$clean" + 'u'
    }
    throw "Invalid color hex '$Hex' in tokens.toml"
}

$sections = [ordered]@{}
$currentSection = ''
$lines = [System.IO.File]::ReadAllLines($TokensTomlPath, [System.Text.Encoding]::UTF8)

foreach ($rawLine in $lines)
{
    $line = ($rawLine -replace '#(?![0-9A-Fa-f]{6,8}").*$', '').Trim()
    if ($line.Length -eq 0 -or $line.StartsWith('#'))
    {
        continue
    }
    if ($line -match '^\[([^\]]+)\]$')
    {
        $currentSection = $Matches[1].Trim()
        if (-not $sections.Contains($currentSection))
        {
            $sections[$currentSection] = [ordered]@{}
        }
        continue
    }
    if ($line -match '^([A-Za-z0-9_]+)\s*=\s*(.+)$')
    {
        $key = $Matches[1].Trim()
        $val = $Matches[2].Trim()
        if ($currentSection.Length -gt 0)
        {
            $sections[$currentSection][$key] = $val
        }
    }
}

$sb = New-Object System.Text.StringBuilder
$null = $sb.AppendLine('#pragma once')
$null = $sb.AppendLine('')
$null = $sb.AppendLine('// AUTO-GENERATED FROM ui/dsd-tokens/tokens.toml by tools/generate_tokens.ps1.')
$null = $sb.AppendLine('// Do not edit manually; update ui/dsd-tokens/tokens.toml and re-run tools/generate_tokens.ps1.')
$null = $sb.AppendLine('')
$null = $sb.AppendLine('#include <juce_graphics/juce_graphics.h>')
$null = $sb.AppendLine('#include <array>')
$null = $sb.AppendLine('#include <cstdint>')
$null = $sb.AppendLine('')
$null = $sb.AppendLine('namespace dsd::tokens')
$null = $sb.AppendLine('{')
$null = $sb.AppendLine('    inline juce::Colour colour(uint32_t argb) noexcept')
$null = $sb.AppendLine('    {')
$null = $sb.AppendLine('        return juce::Colour(argb);')
$null = $sb.AppendLine('    }')
$null = $sb.AppendLine('')

if ($sections.Contains('typography'))
{
    $t = $sections['typography']
    $sans = $t['sans_family'].Trim('"')
    $mono = $t['mono_family'].Trim('"')
    $sizesRaw = $t['sizes_px'].Trim('[', ']') -split ',' | ForEach-Object { $_.Trim() }
    $null = $sb.AppendLine('    namespace typography')
    $null = $sb.AppendLine('    {')
    $null = $sb.AppendLine("        inline constexpr const char* sans_family = `"$sans`";")
    $null = $sb.AppendLine("        inline constexpr const char* mono_family = `"$mono`";")
    $null = $sb.AppendLine("        inline constexpr std::array<int, $($sizesRaw.Count)> sizes_px = { $($sizesRaw -join ', ') };")
    $null = $sb.AppendLine('    } // namespace typography')
    $null = $sb.AppendLine('')
}

if ($sections.Contains('layout'))
{
    $l = $sections['layout']
    $null = $sb.AppendLine('    namespace layout')
    $null = $sb.AppendLine('    {')
    $null = $sb.AppendLine("        inline constexpr int grid_px = $($l['grid_px']);")
    $null = $sb.AppendLine("        inline constexpr int corner_radius_px = $($l['corner_radius_px']);")
    $null = $sb.AppendLine('    } // namespace layout')
    $null = $sb.AppendLine('')
}

$colorMap = @(
    @{ Section = 'shell.colors'; Namespace = 'shell' },
    @{ Section = 'console_metal.colors'; Namespace = 'metal' },
    @{ Section = 'legacy_dialogs.colors'; Namespace = 'legacy' }
)

foreach ($entry in $colorMap)
{
    $secName = $entry.Section
    $nsName = $entry.Namespace
    if (-not $sections.Contains($secName))
    {
        continue
    }
    $null = $sb.AppendLine("    namespace $nsName")
    $null = $sb.AppendLine('    {')
    foreach ($kv in $sections[$secName].GetEnumerator())
    {
        $argb = Convert-HexToArgbLiteral -Hex $kv.Value
        $null = $sb.AppendLine("        inline constexpr uint32_t $($kv.Key) = $argb;")
    }
    $null = $sb.AppendLine("    } // namespace $nsName")
    $null = $sb.AppendLine('')
}

$null = $sb.AppendLine('} // namespace dsd::tokens')

$generatedText = $sb.ToString() -replace "`r`n", "`n"

$cssSb = New-Object System.Text.StringBuilder
$null = $cssSb.AppendLine('/* AUTO-GENERATED FROM ui/dsd-tokens/tokens.toml by tools/generate_tokens.ps1. */')
$null = $cssSb.AppendLine('/* Do not edit manually; update ui/dsd-tokens/tokens.toml and re-run tools/generate_tokens.ps1. */')
$null = $cssSb.AppendLine('')
$null = $cssSb.AppendLine(':root {')
if ($sections.Contains('typography'))
{
    $t = $sections['typography']
    $sans = $t['sans_family'].Trim('"')
    $mono = $t['mono_family'].Trim('"')
    $null = $cssSb.AppendLine("    --font-sans: '$sans', -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Arial, sans-serif;")
    $null = $cssSb.AppendLine("    --font-mono: '$mono', 'Cascadia Mono', Consolas, 'Courier New', monospace;")
}
if ($sections.Contains('layout'))
{
    $l = $sections['layout']
    $null = $cssSb.AppendLine("    --grid-px: $($l['grid_px'])px;")
    $null = $cssSb.AppendLine("    --corner-radius-px: $($l['corner_radius_px'])px;")
}
foreach ($entry in @(@{ Section = 'shell.colors'; Prefix = 'shell' }, @{ Section = 'console_metal.colors'; Prefix = 'metal' }))
{
    if (-not $sections.Contains($entry.Section)) { continue }
    foreach ($kv in $sections[$entry.Section].GetEnumerator())
    {
        $hexClean = $kv.Value.Trim().Trim('"').TrimStart('#').ToUpperInvariant()
        if ($hexClean.Length -eq 8)
        {
            # tokens.toml stores #AARRGGBB -> convert to CSS #RRGGBBAA
            $hexCss = '#' + $hexClean.Substring(2, 6) + $hexClean.Substring(0, 2)
        }
        else
        {
            $hexCss = '#' + $hexClean
        }
        $kebab = $kv.Key.Replace('_', '-')
        $null = $cssSb.AppendLine("    --$($entry.Prefix)-$kebab`: $hexCss;")
    }
}
$null = $cssSb.AppendLine('}')
$generatedCss = $cssSb.ToString() -replace "`r`n", "`n"

if ($Check)
{
    if (-not (Test-Path -LiteralPath $HeaderOutPath))
    {
        throw "Generated header missing: $HeaderOutPath (run .\tools\generate_tokens.ps1)"
    }
    $existingText = [System.IO.File]::ReadAllText($HeaderOutPath, [System.Text.Encoding]::UTF8) -replace "`r`n", "`n"
    if ($existingText -ne $generatedText)
    {
        throw "Source/UI/DSDTokens.h is out of sync with ui/dsd-tokens/tokens.toml (run .\tools\generate_tokens.ps1)."
    }
    if (-not (Test-Path -LiteralPath $CssOutPath))
    {
        throw "Generated WebClient stylesheet missing: $CssOutPath (run .\tools\generate_tokens.ps1)"
    }
    $existingCss = [System.IO.File]::ReadAllText($CssOutPath, [System.Text.Encoding]::UTF8) -replace "`r`n", "`n"
    if ($existingCss -ne $generatedCss)
    {
        throw "WebClient/tokens.css is out of sync with ui/dsd-tokens/tokens.toml (run .\tools\generate_tokens.ps1)."
    }
    Write-Host '[PASS] Source/UI/DSDTokens.h and WebClient/tokens.css match ui/dsd-tokens/tokens.toml'
    exit 0
}

[System.IO.File]::WriteAllText($HeaderOutPath, $generatedText, (New-Object System.Text.UTF8Encoding($false)))
[System.IO.File]::WriteAllText($CssOutPath, $generatedCss, (New-Object System.Text.UTF8Encoding($false)))
Write-Host "Generated $HeaderOutPath and $CssOutPath from $TokensTomlPath"
