[CmdletBinding()]
param(
    [string] $InterfaceAlias = 'Ethernet 2',
    [ValidateSet('Router', 'HalfBridge')]
    [string] $Mode = 'Router'
)

$ErrorActionPreference = 'Stop'
$adapter = Get-NetAdapter -Name $InterfaceAlias
$index = $adapter.ifIndex
$addresses = @(Get-NetIPAddress -InterfaceIndex $index -AddressFamily IPv4 -ErrorAction SilentlyContinue |
    Where-Object { $_.PrefixOrigin -eq 'Dhcp' })
$preferred = @($addresses | Where-Object {
    $_.AddressState -eq 'Preferred' -and
    (($Mode -eq 'HalfBridge' -and $_.PrefixLength -eq 32) -or
     ($Mode -eq 'Router' -and $_.PrefixLength -lt 32))
})
$result = [ordered]@{
    CheckedAtUtc = [DateTime]::UtcNow.ToString('o')
    Interface = $adapter.Name
    Link = [string]$adapter.Status
    Speed = $adapter.LinkSpeed
    Mode = $Mode
    DhcpAddressStates = @($addresses | ForEach-Object { [string]$_.AddressState })
}
if ($adapter.Status -ne 'Up' -or $preferred.Count -ne 1) {
    $result.Result = 'A single preferred DHCP lease for this mode is required.'
    [pscustomobject]$result
    return
}
$lease = $preferred[0]
$result.PrefixLength = $lease.PrefixLength
# Ask Windows for its route from the current lease, without constraining the route to this adapter.
$route = @(Find-NetRoute -LocalIPAddress $lease.IPAddress -RemoteIPAddress '1.1.1.1' -ErrorAction SilentlyContinue |
    Where-Object { $_.CimClass.CimClassName -eq 'MSFT_NetRoute' })
if ($route.Count -ne 1 -or $route[0].InterfaceIndex -ne $index) {
    $result.Result = 'Windows has no unique route to the test address on the selected interface.'
    [pscustomobject]$result
    return
}
$gateway = $route[0].NextHop
$result.SourceRouteUsesAdapter = $true
if ($gateway -and $gateway -ne '0.0.0.0') {
    $gatewayRoute = @(Get-NetRoute -AddressFamily IPv4 -InterfaceIndex $index -DestinationPrefix "$gateway/32" -ErrorAction SilentlyContinue |
        Where-Object { $_.NextHop -eq '0.0.0.0' })
    $result.OnLinkHostRouteToGateway = ($gatewayRoute.Count -gt 0)
    & ping.exe -4 -S $lease.IPAddress -n 1 -w 1500 $gateway | Out-Null
    $result.GatewayPingExit = $LASTEXITCODE
    $neighbors = @(Get-NetNeighbor -InterfaceIndex $index -IPAddress $gateway -ErrorAction SilentlyContinue)
    $result.GatewayNeighbor = @($neighbors | ForEach-Object { [string]$_.State })
}
# A numeric HTTPS endpoint avoids DNS, and a direct connection avoids environment proxy selection.
$code = & curl.exe -q -4 --noproxy '*' --interface $lease.IPAddress --connect-timeout 4 --max-time 8 -s -o NUL -w '%{http_code}' https://1.1.1.1/cdn-cgi/trace
$result.CurlExit = $LASTEXITCODE
$result.HttpStatus = $code
$live = @(Get-NetIPAddress -InterfaceIndex $index -IPAddress $lease.IPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue |
    Where-Object { $_.AddressState -eq 'Preferred' -and $_.PrefixLength -eq $lease.PrefixLength })
$result.LeaseStillPreferred = ($live.Count -eq 1)
[pscustomobject]$result
