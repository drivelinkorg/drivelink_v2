$out='C:\out'; $in='C:\in'; $log="$out\log.txt"; $ProgressPreference='SilentlyContinue'
function Say($t){ "$t" | Out-File -Append -Encoding utf8 $log }
function W([string[]]$a){ Say "> winget $($a -join ' ')"; $n="C:\out\w$([guid]::NewGuid().ToString('N')).txt"
  $line=(($a + '--disable-interactivity') | ForEach-Object { if($_ -match '\s'){ "`"$_`"" } else { $_ } }) -join ' '
  $p=Start-Process "$env:LOCALAPPDATA\Microsoft\WindowsApps\winget.exe" -ArgumentList $line -PassThru -WindowStyle Hidden -RedirectStandardOutput $n; $null=$p.Handle
  $ended=$p.WaitForExit(25000)
  Get-Content $n -Encoding utf8 | Where-Object { $_.Trim() -and $_ -notmatch '[█▒]|^\s*[-\\|/]\s*$' } | ForEach-Object { Say "    $($_.Trim())" }; Remove-Item $n -EA SilentlyContinue
  if($ended){ Say ("    exit 0x{0:x8}" -f $p.ExitCode) } else { $held=[bool](Get-Process smartscreen -EA SilentlyContinue); & taskkill /PID $p.Id /T /F | Out-Null; Say "    STOPPED after 25 s, installer never started (smartscreen running: $held)" } }
function Arp($t){ $e=@(Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*','HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*','HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*' -EA SilentlyContinue | Where-Object DisplayName -match '^DriveLink')
  Say "  [$t] entries $($e.Count): $(($e | ForEach-Object { "$($_.DisplayName) | DisplayVersion=$($_.DisplayVersion) | $($_.PSChildName)" }) -join ' ;; ')"
  $d="$env:LOCALAPPDATA\Programs\DriveLink"; if(Test-Path $d){ Say "  files: $((Get-ChildItem $d | Where-Object Name -match 'only-in|version.txt|gui.exe|unins').Name -join ', ')" } }
function Setup($v){ $p=Start-Process "$in\setup\DriveLink-$v-setup.exe" -ArgumentList '/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART' -PassThru -Wait; Say "> setup $v /VERYSILENT -> exit $($p.ExitCode)"; Arp "after setup $v" }
try {
  Say "user $(whoami), $([Environment]::OSVersion.VersionString)"
  Get-ChildItem "$in\winget\deps\x64" | ForEach-Object { try { Add-AppxPackage $_.FullName -EA Stop; Say "dep $($_.Name)" } catch { Say "dep $($_.Name): $($_.Exception.Message.Split("`n")[0])" } }
  Add-AppxPackage (Get-ChildItem "$in\winget\*.msixbundle").FullName
  $env:Path += ";$env:LOCALAPPDATA\Microsoft\WindowsApps"; Start-Sleep 3
  Say "winget $(winget --version)"
  $server=Start-Job { $l=[Net.HttpListener]::new(); $l.Prefixes.Add('http://127.0.0.1:8099/'); $l.Start(); while($true){ $c=$l.GetContext(); $f='C:\in\setup\'+[uri]::UnescapeDataString($c.Request.Url.AbsolutePath.TrimStart('/')); try { $b=[IO.File]::ReadAllBytes($f); $c.Response.ContentLength64=$b.Length; if($c.Request.HttpMethod -ne 'HEAD'){ $c.Response.OutputStream.Write($b,0,$b.Length) } } catch { $c.Response.StatusCode=404 }; $c.Response.Close() } }
  Start-Sleep 2
  W @('settings','--enable','LocalManifestFiles')
  W @('source','remove','msstore')
  Say '=== A. install v0.3.2, then the app updates itself with a newer setup'
  W @('install','--manifest',"$in\manifest\0.3.2"); Setup '0.3.2'
  W @('list','--id','DriveLink.DriveLink'); W @('list','DriveLink')
  Setup '0.3.2+gcdfee4c'
  W @('list','DriveLink'); W @('upgrade','--manifest',"$in\manifest\0.3.2"); W @('upgrade','--manifest',"$in\manifest\0.3.2+gcdfee4c")
  Say '=== B. Main versions'
  Setup '0.3.3-main.1000+g0000000'
  W @('list','DriveLink')
  foreach($v in '0.3.2','0.3.3-main.999+gffffff0','0.3.3-main.1000+g0000000','0.3.3-main.1001+g0000000','0.3.3'){ Say "-- installed main.1000, offered $v"; W @('upgrade','--manifest',"$in\manifest\$v") }
  Setup '0.3.3'
  foreach($v in '0.3.3-main.1001+g0000000','0.3.3'){ Say "-- installed 0.3.3, offered $v"; W @('upgrade','--manifest',"$in\manifest\$v") }
  Say '=== C. going back with the setup, and with winget'
  Setup '0.3.3-main.1000+g0000000'; Setup '0.3.2'; W @('list','DriveLink')
  Say '=== D. uninstall'
  W @('uninstall','--manifest',"$in\manifest\0.3.2"); Arp 'after uninstall'
} catch { Say "BROKE: $($_ | Out-String)" }
'done' | Out-File "$out\done.txt"
