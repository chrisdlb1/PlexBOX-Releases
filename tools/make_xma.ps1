# Turns every assets\sounds\*.wav into an .xma beside it, for the console's hardware decoder (needs the XDK).
# Run after changing a sound; deploy.py uploads both, the app plays the .xma and falls back to the .wav.
$encoder = Join-Path $env:USERPROFILE "xdk21256\bin\win32\xma2encode.exe"
$folder = Join-Path $PSScriptRoot "..\assets\sounds"
foreach ($wav in Get-ChildItem $folder -Filter *.wav) {
	$xma = [IO.Path]::ChangeExtension($wav.FullName, ".xma")
	& $encoder $wav.FullName /UseLoopPoints /Quality 90 /TargetFile $xma | Out-Null
	if (-not (Test-Path $xma)) { Write-Error "encoding $($wav.Name) failed"; exit 1 }
	"{0,-28} {1,8} -> {2,7} bytes" -f $wav.Name, $wav.Length, (Get-Item $xma).Length
}
