# Exchange a fresh Upstox authorization code for an access token.
# The secret is read from a hidden prompt and is not written into the repo.
# Usage:  powershell -File scripts\upstox_token.ps1

$ErrorActionPreference = "Stop"
$redirectUri = "http://127.0.0.1:5000/callback"
$tokenFile = Join-Path (Split-Path $PSScriptRoot -Parent) ".upstox_token"

Write-Host "Regenerate the API secret in the Upstox developer console if it was pasted into chat."
Write-Host "Open the login URL, approve the app, and copy only the code= value from the address bar."
Write-Host ""

$clientId = Read-Host "API key (client_id)"
$secureSecret = Read-Host "API secret (client_secret)" -AsSecureString
$code = Read-Host "Fresh authorization code"

$secretPtr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secureSecret)
try {
    $clientSecret = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($secretPtr)
} finally {
    [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($secretPtr)
}

if ([string]::IsNullOrWhiteSpace($clientId) -or
    [string]::IsNullOrWhiteSpace($clientSecret) -or
    [string]::IsNullOrWhiteSpace($code)) {
    Write-Error "API key, secret, and code are all required."
}

$body = @{
    code          = $code.Trim()
    client_id     = $clientId.Trim()
    client_secret = $clientSecret
    redirect_uri  = $redirectUri
    grant_type    = "authorization_code"
}

$response = Invoke-RestMethod `
    -Method Post `
    -Uri "https://api.upstox.com/v2/login/authorization/token" `
    -ContentType "application/x-www-form-urlencoded" `
    -Headers @{ Accept = "application/json" } `
    -Body $body

if (-not $response.access_token) {
    Write-Error "Upstox did not return an access_token."
}

Set-Content -Path $tokenFile -Value $response.access_token -NoNewline
Write-Host ""
Write-Host "Token saved to .upstox_token (gitignored). It expires at 3:30 AM."
Write-Host "In WSL, from the NEXUS directory, run:"
Write-Host "  export UPSTOX_ACCESS_TOKEN=`$(cat /mnt/d/NEXUS/.upstox_token)"
Write-Host "  ./build/debug/nexus_engine --config configs/nexus_config.json --env paper"
