param(
    [Parameter(Mandatory = $true)]
    [string]$Source,
    [string]$Output = 'C:\Program Files\EqualizerAPO\VSTPlugins\VoxLock\enrollment_16k.wav',
    [double]$StartSeconds = 0,
    [double]$DurationSeconds = 3,
    [string]$Ffmpeg = ''
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $Source)) {
    throw "Source audio not found: $Source"
}
if ($DurationSeconds -lt 1 -or $DurationSeconds -gt 10) {
    throw "DurationSeconds must be between 1 and 10 (use 3-5 seconds of only the target speaker)."
}
if (-not $Ffmpeg) {
    $cmd = Get-Command ffmpeg.exe -ErrorAction SilentlyContinue
    if ($cmd) {
        $Ffmpeg = $cmd.Source
    } elseif (Test-Path 'C:\ProgramData\chocolatey\lib\ffmpeg\tools\ffmpeg\bin\ffmpeg.exe') {
        $Ffmpeg = 'C:\ProgramData\chocolatey\lib\ffmpeg\tools\ffmpeg\bin\ffmpeg.exe'
    } else {
        throw 'ffmpeg.exe not found. Install ffmpeg or pass -Ffmpeg <path>.'
    }
}

$outDir = Split-Path -Parent $Output
if ($outDir -and -not (Test-Path -LiteralPath $outDir)) {
    New-Item -ItemType Directory -Path $outDir -Force | Out-Null
}

$startText = $StartSeconds.ToString([Globalization.CultureInfo]::InvariantCulture)
$durText = $DurationSeconds.ToString([Globalization.CultureInfo]::InvariantCulture)
& $Ffmpeg -hide_banner -loglevel error -y -ss $startText -t $durText -i $Source -ar 16000 -ac 1 -c:a pcm_s16le $Output
if ($LASTEXITCODE -ne 0) {
    throw "ffmpeg failed with exit code $LASTEXITCODE"
}
if (-not (Test-Path -LiteralPath $Output)) {
    throw "Output was not created: $Output"
}

$bytes = [IO.File]::ReadAllBytes($Output)
if ($bytes.Length -lt 44 -or [Text.Encoding]::ASCII.GetString($bytes, 0, 4) -ne 'RIFF') {
    throw "Output is not a RIFF/WAVE file: $Output"
}
$pos = 12
$format = 0
$channels = 0
$sampleRate = 0
$bits = 0
$dataBytes = 0
while ($pos + 8 -le $bytes.Length) {
    $id = [Text.Encoding]::ASCII.GetString($bytes, $pos, 4)
    $size = [BitConverter]::ToUInt32($bytes, $pos + 4)
    if ($id -eq 'fmt ') {
        $format = [BitConverter]::ToUInt16($bytes, $pos + 8)
        $channels = [BitConverter]::ToUInt16($bytes, $pos + 10)
        $sampleRate = [BitConverter]::ToUInt32($bytes, $pos + 12)
        $bits = [BitConverter]::ToUInt16($bytes, $pos + 22)
    } elseif ($id -eq 'data') {
        $dataBytes = $size
        break
    }
    $pos += 8 + $size + ($size % 2)
}
$seconds = if ($sampleRate -gt 0) { $dataBytes / ($sampleRate * [Math]::Max(1, $channels) * ($bits / 8)) } else { 0 }
Write-Output ("enrollment: {0}" -f $Output)
Write-Output ("format={0} channels={1} sampleRate={2} bits={3} duration={4:F2}s bytes={5}" -f $format, $channels, $sampleRate, $bits, $seconds, $bytes.Length)
if ($sampleRate -ne 16000 -or $channels -ne 1 -or $bits -ne 16) {
    throw "Enrollment must be 16 kHz mono PCM16; got sampleRate=$sampleRate channels=$channels bits=$bits"
}
if ($seconds -lt 1.0 -or $seconds -lt ($DurationSeconds * 0.9)) {
    throw "Enrollment is too short or source shorter than requested ($seconds s for $DurationSeconds s); use a 3-5 s clip of the target speaker."
}
Write-Output 'Check: the clip must contain only the target speaker voice (no other speakers, music, or loud noise).'
