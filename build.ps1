param([ValidateSet('Release', 'Debug', 'Headless')][string]$Configuration = 'Release')
$ErrorActionPreference = 'Stop'
$repo = $PSScriptRoot
$emu = Join-Path $repo 'emulator'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vsroot = & $vswhere -latest -products '*' -property installationPath
if (!$vsroot) { throw 'Visual Studio с компонентами C++ не найдена.' }
if ($Configuration -ne 'Headless') {
    $msbuild = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -find 'MSBuild/**/Bin/MSBuild.exe'
    $vsmajor = [int]((& $vswhere -latest -products '*' -property installationVersion).Split('.')[0])
    $toolset = if ($vsmajor -ge 18) { 'v145' } else { 'v143' }
    & $msbuild (Join-Path $emu 'NEONBTL-VS2015.vcxproj') "-p:Configuration=$Configuration" -p:Platform=Win32 "-p:PlatformToolset=$toolset" -p:WindowsTargetPlatformVersion=10.0 -m -nologo -v:minimal
    if ($LASTEXITCODE) { throw "MSBuild: $LASTEXITCODE" }
    exit
}
$out = Join-Path $repo 'build/headless'
New-Item -ItemType Directory -Force $out | Out-Null
$src = Get-Content -LiteralPath (Join-Path $emu 'Emulator.cpp') -Raw -Encoding UTF8
$src = $src.Replace("`r`n", "`n")
$start = $src.IndexOf('uint32_t Color16Convert(uint16_t color)')
$body = $src.IndexOf('void Emulator_PrepareScreenLines(void* pImageBits, SCREEN_LINE_CALLBACK lineCallback)', $start)
$end = $src.IndexOf("`n}`n", $body) + 3
if ($start -lt 0 -or $body -lt 0 -or $end -lt $body) { throw 'Не найден отрисовщик экрана.' }
[IO.File]::WriteAllText((Join-Path $out 'screen_render.inc'), $src.Substring($start, $end-$start), [Text.UTF8Encoding]::new($false))
$core = 'Board','Disasm','Floppy','Hard','Processor','pit8253','Usart8251','SoundBoard','Ym2149','CardT16','CardT16Chan'
$sources = @($core | ForEach-Object { '"' + (Join-Path $emu "emubase/$_.cpp") + '"' })
$sources += @('emubase/CardT16Xmp.c','emubase/CardT16Tsf.c','SerialTcp.cpp','CardT16Net.cpp','VideoRecorder.cpp' | ForEach-Object { '"' + (Join-Path $emu $_) + '"' })
$vcvars = Join-Path $vsroot 'VC/Auxiliary/Build/vcvars64.bat'
$test = Join-Path $repo 'tests/headless'
$bat = @"
@echo off
call "$vcvars" >nul 2>&1
if errorlevel 1 exit /b 1
cd /d "$out"
cl /nologo /O2 /EHsc /MT /utf-8 /W1 /DWIN32 /DNDEBUG /D_WINDOWS /DNOMINMAX /DNEONBTL_HEADLESS /I"$emu" /I"$emu/emubase" /I"$test" /I"$out" /Feemuhl.exe "$test/main.cpp" $($sources -join ' ') /link /nologo ws2_32.lib
if errorlevel 1 exit /b 1
cl /nologo /O2 /EHsc /MT /utf-8 /W1 /DWIN32 /DNDEBUG /D_WINDOWS /DNOMINMAX /I"$emu" /I"$emu/emubase" /Feunit_usart_pit.exe "$test/unit_usart_pit.cpp" "$emu/emubase/pit8253.cpp" "$emu/emubase/Usart8251.cpp"
if errorlevel 1 exit /b 1
cl /nologo /O2 /EHsc /MT /utf-8 /W1 /DWIN32 /DNDEBUG /D_WINDOWS /DNOMINMAX /I"$emu" /I"$emu/emubase" /Feunit_board.exe "$test/unit_board.cpp" $((@($core | ForEach-Object { $_ + '.obj' }) + @('CardT16Xmp.obj','CardT16Tsf.obj')) -join ' ')
if errorlevel 1 exit /b 1
cl /nologo /O2 /EHsc /MT /utf-8 /W1 /DWIN32 /DNDEBUG /D_WINDOWS /DNOMINMAX /I"$emu" /I"$emu/emubase" /Feunit_t16.exe "$test/unit_t16.cpp" CardT16.obj CardT16Chan.obj CardT16Xmp.obj CardT16Tsf.obj Ym2149.obj
"@
[IO.File]::WriteAllText((Join-Path $out 'compile.cmd'), $bat, [Text.UTF8Encoding]::new($false))
& $env:ComSpec /c (Join-Path $out 'compile.cmd')
if ($LASTEXITCODE) { throw "cl: $LASTEXITCODE" }
