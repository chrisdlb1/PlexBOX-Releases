# Builds build\PlexBOX.xex with the Xbox 360 XDK's own compiler. No Visual Studio needed.
# The XDK is found in $env:PLEXBOX_XDK, else %USERPROFILE%\xdk21256. Its files are never copied into the repo.
$ErrorActionPreference = "Stop"
$version = "0.9.6"
$repo = Split-Path -Parent $PSScriptRoot
$xdk = if ($env:PLEXBOX_XDK) { $env:PLEXBOX_XDK } else { Join-Path $env:USERPROFILE "xdk21256" }
$bin = Join-Path $xdk "bin\win32"
if (-not (Test-Path "$bin\cl.exe")) { throw "No Xbox 360 XDK at $xdk" }
$env:PATH = "$bin;$env:PATH"

$out = Join-Path $repo "build\xbox"
New-Item -ItemType Directory -Force $out | Out-Null
$sources = Get-ChildItem (Join-Path $repo "src\platform\xbox\*.cpp")
$tls = Join-Path $repo "third_party\mbedtls"
$json = Join-Path $repo "third_party\cjson"
$defines = @("/I$json", "/I$repo\third_party\minimp3", "/I$repo\third_party\faad2\include", "/I$repo\third_party\a52dec\include", "/I$repo\third_party\dr_flac", "/DMBEDTLS_USER_CONFIG_FILE=\`"mbedtls_user_config.h\`"", "/I$tls\include", "/I$repo\src\platform\xbox")

# mbedTLS is built once; delete build\xbox\mbedtls.lib after changing its configuration.
if (-not (Test-Path "$out\mbedtls.lib")) {
    New-Item -ItemType Directory -Force "$out\mbedtls" | Out-Null
    & "$bin\cl.exe" /nologo /c /O2 /MT /W0 /D_XBOX /DNDEBUG $defines "/I$repo\src\platform\xbox\shim" "/I$xdk\include\xbox" `
        "/I$xdk\TechPreview\Jul12Compiler\include\xbox" "/Fo$out\mbedtls\\" (Get-ChildItem "$tls\library\*.c").FullName
    if ($LASTEXITCODE) { throw "mbedTLS compile failed" }
    & "$bin\lib.exe" /nologo "/OUT:$out\mbedtls.lib" "$out\mbedtls\*.obj"
    if ($LASTEXITCODE) { throw "mbedTLS library failed" }
}

# The sound decoders (C) are built once too; delete build\xbox\codecs.lib after changing them.
if (-not (Test-Path "$out\codecs.lib")) {
    $faad = Join-Path $repo "third_party\faad2"
    $a52 = Join-Path $repo "third_party\a52dec"
    foreach ($codec in "faad", "a52") {
        New-Item -ItemType Directory -Force "$out\$codec" | Out-Null
    }
    & "$bin\cl.exe" /nologo /c /O2 /MT /W0 /D_XBOX /DNDEBUG "/FI$repo\src\codecs\faad_xdk.h" "/I$repo\src\codecs" /DSTDC_HEADERS /DHAVE_STDINT_H /DWORDS_BIGENDIAN=1 `
        /DHAVE_STRING_H /DHAVE_MEMCPY "/I$faad\include" "/I$faad\libfaad" "/I$xdk\include\xbox" `
        "/I$xdk\TechPreview\Jul12Compiler\include\xbox" "/Fo$out\faad\\" (Get-ChildItem "$faad\libfaad\*.c").FullName
    if ($LASTEXITCODE) { throw "FAAD2 compile failed" }
    & "$bin\cl.exe" /nologo /c /O2 /MT /W0 /D_XBOX /DNDEBUG "/I$repo\src\codecs" "/I$repo\src\codecs\xbox" "/I$a52\include" `
        "/I$a52\liba52" "/I$xdk\include\xbox" "/I$xdk\TechPreview\Jul12Compiler\include\xbox" "/Fo$out\a52\\" `
        (Get-ChildItem "$a52\liba52\*.c").FullName
    if ($LASTEXITCODE) { throw "a52dec compile failed" }
    & "$bin\lib.exe" /nologo "/OUT:$out\codecs.lib" "$out\faad\*.obj" "$out\a52\*.obj"
    if ($LASTEXITCODE) { throw "codec library failed" }
}

& "$bin\cl.exe" /nologo /c /O2 /MT /W3 /WX /GR- /EHsc $defines /D_XBOX /DNDEBUG "/DPLEXBOX_VERSION=\`"$version\`"" `
    "/I$xdk\include\xbox" "/I$xdk\TechPreview\Jul12Compiler\include\xbox" "/Fo$out\\" $sources.FullName
if ($LASTEXITCODE) { throw "compile failed" }

& "$bin\cl.exe" /nologo /c /O2 /MT /W0 /D_XBOX /DNDEBUG "/I$xdk\include\xbox" `
    "/I$xdk\TechPreview\Jul12Compiler\include\xbox" "/Fo$out\cJSON.obj" "$json\cJSON.c"
if ($LASTEXITCODE) { throw "cJSON compile failed" }

# the name and icon dashboards read from the XEX itself
& python "$repo\tools\make_spa.py" "$out\title.xdbf" $version
if ($LASTEXITCODE) { throw "title info failed" }

& "$bin\link.exe" /nologo "/OUT:$out\PlexBOX.exe" "/XEXSECTION:504C4258=$out\title.xdbf" "/LIBPATH:$xdk\lib\xbox" `
    ($sources | ForEach-Object { "$out\$($_.BaseName).obj" }) "$out\cJSON.obj" `
    xapilib.lib libcmt.lib xboxkrnl.lib d3d9.lib d3dx9.lib xgraphics.lib xnet.lib `
    "$out\mbedtls.lib" "$out\codecs.lib" xav.lib xauth.lib xhttp.lib xaudio2.lib x3daudio.lib xmcore.lib
if ($LASTEXITCODE) { throw "link failed" }

& "$bin\imagexex.exe" /nologo "/CONFIG:$repo\src\platform\xbox\xex.xml" "/OUT:$repo\build\PlexBOX.xex" "$out\PlexBOX.exe"
if ($LASTEXITCODE) { throw "XEX packing failed" }
Get-Item "$repo\build\PlexBOX.xex" | Select-Object Name, Length, LastWriteTime
