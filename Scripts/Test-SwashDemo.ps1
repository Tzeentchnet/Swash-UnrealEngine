# Run after building UnrealShoreEditor. Work in a new host so failures cannot touch authored assets.
param([Parameter(Mandatory)][string]$EngineRoot)
$ErrorActionPreference = 'Stop'
$Editor = Join-Path $EngineRoot 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
$ProjectRoot = Split-Path $PSScriptRoot
$Trial = Join-Path $ProjectRoot ('Saved/SwashTrial_' + [guid]::NewGuid().ToString('N'))
$Project = Join-Path $Trial 'UnrealShore.uproject'
$Plugin = 'Plugins/SwashShore'
New-Item -ItemType Directory -Path "$Trial/$Plugin/Binaries/Win64","$Trial/Binaries/Win64","$Trial/Content","$Trial/Saved/Logs" | Out-Null
Copy-Item "$ProjectRoot/UnrealShore.uproject","$ProjectRoot/Config" -Destination $Trial -Recurse
Copy-Item "$ProjectRoot/$Plugin/SwashShore.uplugin","$ProjectRoot/$Plugin/Shaders" -Destination "$Trial/$Plugin" -Recurse
foreach ($Dir in 'Binaries/Win64',"$Plugin/Binaries/Win64") {
    Copy-Item "$ProjectRoot/$Dir/UnrealEditor*.dll","$ProjectRoot/$Dir/UnrealEditor.modules" -Destination "$Trial/$Dir"
}

function Invoke-SwashTrial {
    param([string]$Name, [string[]]$Options, [string]$Expected, [switch]$ShouldFail)
    $Log = "$Trial/Saved/Logs/$Name.log"
    & $Editor $Project @Options -unattended -nop4 -nosplash -NoSound -NoLiveCoding -NoCrashDialog "-abslog=$Log"
    if (($LASTEXITCODE -ne 0) -ne $ShouldFail.IsPresent -or !(Select-String -LiteralPath $Log -SimpleMatch $Expected -Quiet)) {
        throw "Unexpected result from $Name ($LASTEXITCODE). Inspect $Log"
    }
}

$Builder = @('-run=SwashDemoBuilder', '-AllowCommandletRendering', '-RenderOffscreen')
$NewSet = $Builder + @('-BuildDemo','-SetName=Coast','-PluginContent')
Invoke-SwashTrial 'Generate' $NewSet 'Saved=1'
$Map = '/Game/SwashGenerated/Coast/Maps/SwashBeachDemo'
$Set = "$Trial/$Plugin/Content/Generated/Coast"
$Files = @("$Trial/Content/SwashGenerated/Coast/Maps/SwashBeachDemo.umap","$Set/M_SwashOcean.uasset")
$Before = Get-FileHash -LiteralPath $Files
Invoke-SwashTrial 'Validate' @('-run=SwashDemoBuilder','-SetName=Coast','-nullrhi') 'validated SwashBeachDemo'
Invoke-SwashTrial 'Conflict' ($NewSet + '-SkipBuild') 'conflicts with' -ShouldFail
Invoke-SwashTrial 'Refusal' $NewSet 'refusing existing' -ShouldFail
Invoke-SwashTrial 'Checks' ($Builder + '-SetName=Coast' + '-RunChecks') 'simulation checks passed'
Invoke-SwashTrial 'Game' @($Map,'-game','-SwashSmokeTest','-RenderOffscreen') 'SwashSmokeTest: passed=1'
# The trial host is disposable. Hide one dependency to ensure validation fails before transient RT creation.
Rename-Item -LiteralPath "$Set/RT_SwashDrift.uasset" -NewName 'RT_SwashDrift.hidden'
Invoke-SwashTrial 'Broken' @('-run=SwashDemoBuilder','-SetName=Coast','-nullrhi') 'failed validation' -ShouldFail
if (Compare-Object $Before (Get-FileHash -LiteralPath $Files) -Property Path,Hash) { throw 'Map or material changed' }
Write-Output "Swash checks passed. Trial and logs retained in $Trial"
