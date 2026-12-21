# Uploads the zip that package.ps1 made to a Backblaze B2 bucket, as one file. Big files go up in parts,
# which the web console won't do over 500 MB.
#
#   powershell -ExecutionPolicy Bypass -File tools\upload-b2.ps1 -Bucket <your bucket name> [-Zip <path>] [-Name <name in the bucket>]
#
# The first time, it installs Backblaze's own command line tool (pip install b2) and asks for an application key:
# make one in the Backblaze web console under Application Keys, for this bucket, with read and write. The key is
# typed here and kept by the b2 tool in your user folder (~/.b2_account_info); this script never sees or stores it.
param(
    [Parameter(Mandatory = $true)][string]$Bucket,
    [string]$Zip = "",
    [string]$Name = "zRay.zip"
)
$ErrorActionPreference = "Stop"
if (-not $Zip) { $Zip = Join-Path $PSScriptRoot "..\..\share\zRay.zip" }	# (PowerShell 5.1 has no $PSScriptRoot yet in param defaults)
$Zip = (Resolve-Path $Zip).Path
Write-Host "Zip: $Zip"
$ErrorActionPreference = "Continue"		# from here on, b2 and pip report by their exit codes (5.1 would stop at any line they print to stderr)

if (-not (Get-Command b2 -ErrorAction SilentlyContinue)) {
    Write-Host "Installing Backblaze's b2 tool (pip install b2)..."
    python -m pip install --user --upgrade b2
    if ($LASTEXITCODE -ne 0) { throw "Couldn't install b2." }
    $scripts = python -c "import sysconfig; print(sysconfig.get_path('scripts', 'nt_user'))"
    $env:Path = "$scripts;$env:Path"
    if (-not (Get-Command b2 -ErrorAction SilentlyContinue)) { throw "b2 installed, but isn't on the path: look in $scripts" }
}

# Signed in already? If not, b2 asks for the key ID and the key.
b2 account get *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "Paste your Backblaze application key ID and key when asked."
    b2 account authorize
    if ($LASTEXITCODE -ne 0) { throw "Backblaze didn't accept the key." }
}

$mb = [math]::Round((Get-Item $Zip).Length / 1MB)
Write-Host "Uploading $Zip ($mb MB) to $Bucket as $Name..."
b2 file upload --content-type application/zip $Bucket $Zip $Name
if ($LASTEXITCODE -ne 0) { throw "The upload failed." }
Write-Host "Done. To get its link: b2 file url b2://$Bucket/$Name"
