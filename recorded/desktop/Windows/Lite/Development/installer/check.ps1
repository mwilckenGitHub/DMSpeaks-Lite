# Private smoke test of the real EXE. Use only an empty test workspace.
param([Parameter(Mandatory)][string]$Folder, [switch]$FirstInstall, [switch]$Maintain)
$ErrorActionPreference="Stop"
$Folder=(Resolve-Path -LiteralPath $Folder).Path
$setup=Join-Path $Folder 'DMSpeaks-Lite-Setup-Windows-x64.exe'
$test=Join-Path $Folder 'Setup QA'
$homeApp=Join-Path $test Lite
$game=Join-Path $test 'World of Warcraft\_forever_'
$ui=Join-Path $game Interface
$addon=Join-Path $ui 'AddOns\DMSpeaksLiteQuest'
$zip=Join-Path $homeApp 'app\DMSpeaks-WoW.zip'
$pin='7bbaa528607654f8b244ec87fcdc750431997b1f4c4a6a0423f5f156e983f7f6'
function Require([bool]$ok,[string]$name) {
    if(!$ok){ throw "Failed $name" }
    Write-Output "PASS $name"
}
function Invoke-Setup([string]$file, [string]$options, [int]$expected=0) {
    $run=Start-Process -FilePath $file -ArgumentList "/S /SANDBOX $options" -WorkingDirectory $Folder -Wait -PassThru
    Require ($run.ExitCode -eq $expected) "$options exit $($run.ExitCode)"
}
function Invoke-Maintenance([string]$command) {
    # _?= prevents NSIS copying itself to the Windows temp folder. Run a
    # verified copy beside Setup so its sandbox stays rooted at the fixture.
    $maintenance=Join-Path $Folder 'TestMaintenance.exe'
    Copy-Item -LiteralPath "$homeApp\Uninstall.exe" -Destination $maintenance -Force
    Require ((Get-FileHash -LiteralPath $maintenance).Hash -eq (Get-FileHash -LiteralPath "$homeApp\Uninstall.exe").Hash) "maintenance bytes"
    Invoke-Setup $maintenance "$command _?=$homeApp"
    Remove-Item -LiteralPath $maintenance
}
function Assert-Install {
    foreach($module in 'Quests','Gossip','World','Names','Status'){
        Require (Test-Path -LiteralPath "$addon$module\DMSpeaksLiteQuest$module.toc") "installed $module"
    }
    Require (Test-Path -LiteralPath "$addon\Waveform.tga") "minimap artwork"
    Require ((Get-FileHash -LiteralPath $zip).Hash -eq $pin) 'embedded ZIP'
    Require ((Test-Path -LiteralPath "$addon\DMSpeaksLiteQuest.toc") -and (Test-Path -LiteralPath "$addon\Catalog.lua")) 'TOC and catalog'
    Require (@(Get-ChildItem -LiteralPath "$addon\Recordings" -File -Filter *.ogg).Count -eq 8997) '8997 Ogg files'
    Require (@(Get-ChildItem -LiteralPath $addon -Recurse -File -Filter *.wav).Count -eq 0) 'no WAV masters'
    $link=(New-Object -ComObject WScript.Shell).CreateShortcut("$test\Menu.lnk")
    Require (($link.TargetPath -eq "$homeApp\app\bin\dmspeaks_lite.exe") -and ($link.Arguments -eq ('--pack "' + $zip + '" --game "' + $game + '"'))) 'shortcut opens the installed ZIP and roster'
    Require (Select-String -LiteralPath "$addon\Panel.lua" -SimpleMatch 'saved.playerGUID' -Quiet) 'installed character sync'
    foreach($program in 'dmspeaks_lite','dmspeaks_game','dmspeaks_voices','dmspeaks_speech') {
        $image=[IO.File]::ReadAllBytes("$homeApp\app\bin\$program.exe")
        $pe=[BitConverter]::ToInt32($image,60)
        Require (([BitConverter]::ToUInt16($image,($pe+92))) -eq 2) "$program has no console"
    }
    Require (Test-Path -LiteralPath "$homeApp\app\plugins\platforms\qwindows.dll") 'Windows plugin'
}
if($FirstInstall) {
    if(Test-Path -LiteralPath $test){throw 'Test root already occupied'}
    New-Item -Path $test -ItemType Directory|Out-Null
    Set-Content -LiteralPath "$test\fixture.txt" 'DMSpeaks setup test'
    Invoke-Setup $setup '' 6
    Invoke-Setup $setup '/ACCEPTEULA' 4
    New-Item -ItemType Directory -Path $game -Force|Out-Null
    New-Item -ItemType File -Path "$game\Wow.exe"|Out-Null
    Invoke-Setup $setup '/ACCEPTEULA'
    Assert-Install
    Require (!(Test-Path -LiteralPath "$test\Desktop.lnk")) 'default Start menu only'
    Write-Output 'FIRST INSTALL OK'
}
if($Maintain) {
    Require ((Get-Content -LiteralPath "$test\fixture.txt") -eq "DMSpeaks setup test") 'sandbox sentinel'
    Assert-Install
    Invoke-Maintenance '/SHORTCUTS /DESKTOP'
    Require (Test-Path -LiteralPath "$test\Desktop.lnk") 'desktop shortcut added'
    New-Item -ItemType Directory -Path "$ui\AddOns\AnotherAddon","$game\WTF","$homeApp\Names" -Force|Out-Null
    $personal=@("$ui\AddOns\AnotherAddon\example.txt","$game\WTF\SavedVariables.lua","$homeApp\Names\Sample.ogg")
    foreach($item in $personal){Set-Content -LiteralPath $item 'keep me'}
    $clip=Get-ChildItem -LiteralPath "$addon\Recordings" -File |Select-Object -First 1
    $hash=(Get-FileHash -LiteralPath $clip.FullName).Hash
    Remove-Item -LiteralPath $clip.FullName
    Set-Content -LiteralPath "$addon\extra.txt" 'preserve change'
    $loose=Join-Path "$addon\Recordings" 'unmanaged-test.ogg'
    Set-Content -LiteralPath $loose 'private fixture'
    $looseHash=(Get-FileHash -LiteralPath $loose).Hash
    Invoke-Maintenance '/REPAIR'
    Require ((Get-FileHash -LiteralPath $clip.FullName).Hash -eq $hash) 'restored missing clip'
    $backup=Get-ChildItem -LiteralPath $ui -Directory -Filter 'DMSpeaks-backup-*' |Select-Object -First 1
    Require ((Get-Content -LiteralPath "$($backup.FullName)\extra.txt") -eq 'preserve change') 'preserved customized folder'
    Require (!(Test-Path -LiteralPath $loose)) 'unmanaged clip isolated from stock playback'
    Require ((Get-FileHash -LiteralPath "$($backup.FullName)\Recordings\unmanaged-test.ogg").Hash -eq $looseHash) 'custom recording preserved in backup'
    # Reinstall from the same stock input without accumulating a second game tree.
    $before=@(Get-ChildItem -LiteralPath $ui -Directory -Filter 'DMSpeaks-backup-*').Count
    Invoke-Setup $setup '/ACCEPTEULA'
    Assert-Install
    Require (@(Get-ChildItem -LiteralPath $ui -Directory -Filter 'DMSpeaks-backup-*').Count -eq $before) 'stock upgrade without a duplicate recording tree'
    Require (Test-Path -LiteralPath "$test\Desktop.lnk") 'shortcut preference retained'
    Invoke-Maintenance '/REMOVE'
    foreach($item in $personal){Require ((Get-Content -LiteralPath $item) -eq 'keep me') "preserved $item"}
    foreach($item in @($addon,"$homeApp\app","$test\Desktop.lnk","$test\Menu.lnk","$homeApp\Uninstall.exe")){Require (!(Test-Path -LiteralPath $item)) "removed $item"}
    foreach($module in 'Quests','Gossip','World','Names','Status'){
        Require (!(Test-Path -LiteralPath "$addon$module")) "removed $module"
    }
    Write-Output 'MAINTENANCE OK' 
}
