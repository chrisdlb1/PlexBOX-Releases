# Shares this PC's Wi-Fi with an Xbox plugged straight into its Ethernet port (Windows Internet Connection
# Sharing). Needs admin. Undo:  share-internet.ps1 -Off
param([switch]$Off, [string]$From = "Wi-Fi", [string]$To = "Ethernet", [string]$Log = "$env:TEMP\plexbox-share.log")

$ErrorActionPreference = "Stop"
try {
    $share = New-Object -ComObject HNetCfg.HNetShare
    $found = @{}
    foreach ($connection in $share.EnumEveryConnection) {
        $name = $share.NetConnectionProps.Invoke($connection).Name
        $config = $share.INetSharingConfigurationForINetConnection.Invoke($connection)
        if ($config.SharingEnabled) { $config.DisableSharing() }
        $found[$name] = $config
    }
    if ($Off) {
        Remove-NetFirewallRule -DisplayName "PlexBOX log" -ErrorAction SilentlyContinue
        "sharing is off" | Out-File $Log -Encoding utf8
        exit 0
    }
    $found[$From].EnableSharing(0)  # 0: the side with the internet
    $found[$To].EnableSharing(1)    # 1: the side that gets it
    if (-not (Get-NetFirewallRule -DisplayName "PlexBOX log" -ErrorAction SilentlyContinue)) {
        New-NetFirewallRule -DisplayName "PlexBOX log" -Direction Inbound -Protocol UDP -LocalPort 7371 `
            -RemoteAddress LocalSubnet -Action Allow | Out-Null
    }
    "sharing $From with $To" | Out-File $Log -Encoding utf8
} catch {
    "FAILED: $($_.Exception.Message)" | Out-File $Log -Encoding utf8
    exit 1
}
