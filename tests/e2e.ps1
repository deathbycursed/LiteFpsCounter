# 실측 검증: 고정 FPS 렌더러(lfc_testapp)를 여러 모드로 띄우고 LiteFpsCounter 가 잰 FPS 와 비교한다.
#   관리자 PowerShell 에서:  .\tests\e2e.ps1            (빌드 폴더 기본값 build\Release)
#                           .\tests\e2e.ps1 -Bin C:\b\Release -Fps 120
# 시나리오마다 렌더러를 띄우고 LiteFpsCounter 를 --target-pid 로 그 렌더러에 고정해 --log 로 기록한 뒤,
# 마지막 측정 줄의 FPS 를 렌더러 자체 값과 비교한다. 실패가 있으면 종료 코드 1.
param(
    [string]$Bin = "build\Release",
    [double]$Fps = 50,        # 기본 시나리오 목표 FPS (모니터 주사율보다 낮게)
    [double]$Seconds = 12,    # 시나리오당 렌더러 실행 시간
    [string]$Out = "",        # 로그 폴더 (기본: 임시 폴더)
    [string]$Lfc = "",        # 측정할 LiteFpsCounter.exe (기본: $Bin 의 것. 이전 릴리즈와 비교할 때)
    [string[]]$Only = @()     # 이 이름의 시나리오만 실행 (예: -Only gl,d3d11)
)
$ErrorActionPreference = "Stop"
$Bin = (Resolve-Path $Bin).Path
if (-not $Out) { $Out = Join-Path ([IO.Path]::GetTempPath()) ("lfc_e2e_" + [DateTime]::Now.ToString("yyyyMMdd_HHmmss")) }
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$Out = (Resolve-Path $Out).Path   # 렌더러는 빌드 폴더에서 실행되므로 절대 경로로
$app = Join-Path $Bin "lfc_testapp.exe"
$lfc = if ($Lfc) { (Resolve-Path $Lfc).Path } else { Join-Path $Bin "LiteFpsCounter.exe" }

# name, 렌더러 인수, 기대 조건
$scenarios = @(
    @{ Name = "d3d11";         Args = @("d3d11", $Fps) },
    @{ Name = "d3d11 stutter"; Args = @("d3d11", $Fps, "stutter") },
    @{ Name = "d3d11 ptest";   Args = @("d3d11", $Fps, "ptest") },
    @{ Name = "d3d11 dnw";     Args = @("d3d11", 1000, "dnw"); ExpectStop = $true },
    @{ Name = "gl";            Args = @("gl", $Fps) },
    @{ Name = "fg-pcl:4";      Args = @("d3d11", ($Fps * 4), "fg-pcl:4"); FgMul = 4 },
    @{ Name = "fg-ipm:2";      Args = @("d3d11", ($Fps * 2), "fg-ipm:2"); FgMul = 2 },
    # 프로세스 11개짜리 대상 + 대상 밖에서 4배 fps 로 그리는 렌더러: 소스를 잡은 뒤 Provider PID 필터가 걸려
    # 다른 렌더러의 Present 이벤트가 들어오지 않아야 한다 (초당 콜백 수가 대상 fps 근처)
    @{ Name = "many-procs";    Args = @("d3d11", $Fps, "procs:10"); Noise = ($Fps * 4) },
    # 비교용: 기존 코어별 ETW 버퍼 (버퍼 수 비교)
    @{ Name = "d3d11 percpu";  Args = @("d3d11", $Fps); LfcArgs = @("--per-cpu-buffers") }
)

if ($Only.Count) { $scenarios = @($scenarios | Where-Object { $Only -contains $_.Name }) }

$failed = 0
$rows = @()
$dumps = @()
foreach ($s in $scenarios) {
    $tag = ($s.Name -replace '[^a-z0-9]+', '_')
    $res = Join-Path $Out "$tag.app.txt"
    $log = Join-Path $Out "$tag.lfc.log"
    Remove-Item $res, $log -ErrorAction SilentlyContinue

    $extra = if ($s.Args.Count -gt 2) { @($s.Args[2..($s.Args.Count - 1)]) } else { @() }
    $a = @($s.Args[0], $s.Args[1], $Seconds, "`"$res`"") + $extra
    # 대상 밖의 다른 렌더러 (대상 프로세스 트리에 들지 않음)
    $noise = $null
    if ($s.Noise) {
        $noiseRes = Join-Path $Out "$tag.noise.txt"
        $noise = Start-Process -FilePath $app -ArgumentList @("d3d11", $s.Noise, ($Seconds + 2), "`"$noiseRes`"") -PassThru -WorkingDirectory $Bin
    }
    $p = Start-Process -FilePath $app -ArgumentList $a -PassThru -WorkingDirectory $Bin
    Start-Sleep -Milliseconds 800
    # 렌더러가 끝나기 1.5초 전에 측정을 멈춘다 (마지막 줄이 정상 렌더링 중의 값이 되도록)
    $measure = [int][Math]::Max(3, $Seconds - 2.5)
    $lfcArgs = @("--target-pid", $p.Id, "--log", "`"$log`"", "--exit-after", $measure)
    if ($s.LfcArgs) { $lfcArgs += $s.LfcArgs }
    $q = Start-Process -FilePath $lfc -ArgumentList $lfcArgs -PassThru
    $q.WaitForExit()
    $p.WaitForExit()
    if ($noise) { $noise.WaitForExit() }

    $ok = $true
    $warn = $false
    $note = ""
    $ref = if (Test-Path $res) { Get-Content $res -Raw } else { "" }
    $lines = if (Test-Path $log) { @(Get-Content $log | Where-Object { $_ -match '^\[\d\d:\d\d:\d\d\]' }) } else { @() }
    $refFps = if ($ref -match 'last1s_fps=([\d.]+)') { [double]$Matches[1] } else { -1 }
    $last = if ($lines.Count) { $lines[-1] } else { "" }
    $gotFps = if ($last -match 'FPS\s+(\d+)') { [int]$Matches[1] } else { -1 }
    # 초당 ETW 콜백 수 (처음·마지막 측정 줄의 cb 차이 / 시간 차이): 이벤트 구독 비용 비교용
    $cbRate = -1
    if ($lines.Count -ge 2 -and $lines[0] -match '^\[(\d\d):(\d\d):(\d\d)\].*cb=(\d+)') {
        $t0 = [int]$Matches[1] * 3600 + [int]$Matches[2] * 60 + [int]$Matches[3]; $c0 = [double]$Matches[4]
        if ($last -match '^\[(\d\d):(\d\d):(\d\d)\].*cb=(\d+)') {
            $t1 = [int]$Matches[1] * 3600 + [int]$Matches[2] * 60 + [int]$Matches[3]
            if ($t1 -gt $t0) { $cbRate = [Math]::Round(([double]$Matches[4] - $c0) / ($t1 - $t0)) }
        }
    }
    if ($refFps -le 0 -or $gotFps -lt 0) {
        $ok = $false
        $note = if ($refFps -le 0) { "렌더러 결과 없음" } else { "LiteFpsCounter 측정 줄 없음" }
    } else {
        $err = [Math]::Abs($gotFps - $refFps) / $refFps
        if ($err -gt 0.03) {
            if ($last -match 'src=DWM\b') {
                # Present 이벤트가 없어 DWM 합성 기준으로 대체 측정한 경우 (GPU 없는 러너의 소프트웨어 OpenGL 등).
                # 대체 측정은 정확도 보장 대상이 아니므로 실패로 세지 않고 표시만 한다
                $warn = $true; $note = "FPS 차이 {0:P1}, DWM 대체 측정" -f $err
            } else { $ok = $false; $note = "FPS 차이 {0:P1}" -f $err }
        }
    }
    if ($s.Noise) {
        if ($last -notmatch 'pf=8\b') { $ok = $false; $note += " Provider PID 필터 안 걸림" }
        if ($cbRate -ge ($refFps + $s.Noise / 2)) { $ok = $false; $note += " 다른 렌더러 이벤트가 들어옴" }
    }
    if ($s.ExpectStop -and $last -notmatch 'stop=1') { $ok = $false; $note += " Present 끝 이벤트 구독 안 됨" }
    if ($s.FgMul) {
        if ($last -notmatch "fg=x$($s.FgMul)") { $ok = $false; $note += " 프레임 생성 x$($s.FgMul) 미검출" }
    }
    if ($s.ExpectStop -and $ref -match 'dnw_fails=(\d+)') { $note += " (DO_NOT_WAIT 실패 재시도 $($Matches[1])회)" }
    if (-not $ok -or $warn) {
        if (-not $ok) { $failed++ }
        $dumps += "--- $($s.Name): $($ref.Trim())"
        $dumps += @($lines | Select-Object -Last 3)
    }
    $rows += [pscustomobject]@{ 시나리오 = $s.Name; 렌더러 = $refFps; LiteFpsCounter = $gotFps; "콜백/s" = $cbRate; 버퍼 = $(if ($last -match 'buf=(\d+)') { [int]$Matches[1] } else { "-" }); 결과 = $(if (-not $ok) { "FAIL" } elseif ($warn) { "주의" } else { "OK" }); 비고 = $note.Trim() }
}
Write-Host "LiteFpsCounter: $lfc"
$rows | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
if ($dumps.Count) { Write-Host "실패·주의 시나리오의 렌더러 결과와 마지막 측정 줄:"; $dumps | ForEach-Object { Write-Host $_ } }
Write-Host "로그: $Out"
if ($failed) { Write-Host "$failed 개 실패"; exit 1 }
Write-Host "모두 통과"
exit 0
