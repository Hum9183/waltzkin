param(
    [Parameter(Mandatory=$true, Position=0)]
    [ValidateSet('status','profiler','section','raster','path','environment','assets','models','preset','materials','assign','mask','exposure','exposureenabled','knee','softclip','denoise','actualsize','skybox','shadows','bounces','snee','ssscap','sssrgb','sssexit','metalms','metalfresnel','metalwidthlimit','rasterfresnel','expensive','select','capture','saveimage','fresnel','camera','orbit','fov','resolution','distribution','visibility','geometry','denominator','cameraaa','samples','filteredspecular','specularibl','specularmipbias','specularlobes')]
    [string]$Action,
    [Parameter(Position=1)][string]$Value,
    [int]$TimeoutSeconds = 90
)
$ErrorActionPreference = 'Stop'
$directory = Join-Path $PSScriptRoot 'build'
$request = Join-Path $directory 'control.request'
$reply = Join-Path $directory 'control.reply'
if (Test-Path -LiteralPath $request) { throw 'Another request is pending' }
$temp = Join-Path $directory ([Guid]::NewGuid().ToString() + '.request.tmp')
if ($Value -match '[\r\n]') { throw 'Expected one argument on a single line' }
[IO.File]::WriteAllText($reply, '')
[IO.File]::WriteAllText($temp, "$Action $Value", [Text.Encoding]::ASCII)
[IO.File]::Move($temp, $request)
$deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
do {
    Start-Sleep -Milliseconds 100
    try { $result = [IO.File]::ReadAllText($reply) } catch [IO.IOException] { continue }
    if ($result.EndsWith("`n")) {
        if (!$result.StartsWith('ok ')) { throw $result.Trim() }
        $result.Trim()
        return
    }
} while ([DateTime]::UtcNow -lt $deadline)
throw 'waltzkin did not respond. Check that the window is open and visible.'
