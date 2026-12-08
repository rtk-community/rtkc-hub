# Essai Windows, sans Docker et sans WireGuard.
# 1. Les fichiers que .gitattributes force en LF ne doivent pas contenir de CR
#    après l'extraction Git (sinon les conteneurs redémarrent en boucle).
# 2. Le bloc .env de deploy/install.ps1 est exécuté dans un dossier temporaire.
#    Chaque variable exigée par docker-compose.yml (${NOM:?...}) et
#    HOST_AGENT_TOKEN doivent être non vides. Le .env du dépôt n'est pas touché.
#Requires -Version 5.1
$ErrorActionPreference = 'Stop'
$root = (git rev-parse --show-toplevel).Trim()
Set-Location $root

function Fail($m) { Write-Host "ERREUR : $m" -ForegroundColor Red; exit 1 }

# --- Fins de ligne ------------------------------------------------------------------------
$patterns = @()
$casterBrut = $false
foreach ($line in Get-Content -LiteralPath '.gitattributes') {
  $t = $line.Trim()
  if ($t.Length -eq 0 -or $t.StartsWith('#')) { continue }
  if ($t -match '^(\S+)\s+.*\beol=lf\b') { $patterns += $Matches[1] }
  # Copie épinglée du caster : octets tels quels (CRLF voulus dans ses fichiers d'essai).
  if ($t -match '^caster/\*\*\s+-text\s+-eol$') { $casterBrut = $true }
}
if ($patterns.Count -eq 0) { Fail 'aucune règle eol=lf dans .gitattributes' }
$bad = @()
foreach ($pat in $patterns) {
  $listed = git ls-files -- $pat
  if (-not $listed) { continue }
  foreach ($rel in $listed) {
    if (-not $rel) { continue }
    # Seule exception : un fichier de caster/ (à la racine) dont l'attribut eol effectif est
    # retiré par la règle « caster/** -text -eol ». Tout autre fichier reste vérifié.
    if ($casterBrut -and $rel.StartsWith('caster/')) {
      $eff = (git check-attr eol -- $rel | Out-String).Trim()
      if ($eff -match ': eol: unset$') { continue }
    }
    $path = Join-Path $root ($rel -replace '/', '\')
    if (-not (Test-Path -LiteralPath $path)) { continue }
    $text = [IO.File]::ReadAllText($path)
    if ($text.Contains("`r")) { $bad += $rel }
  }
}
if ($bad.Count -gt 0) {
  $bad | Select-Object -First 20 | ForEach-Object { Write-Host $_ }
  Fail ("CRLF dans {0} fichier(s) couvert(s) par .gitattributes" -f $bad.Count)
}
Write-Host "fins de ligne : aucun CR dans les fichiers eol=lf"

# --- Variables exigées --------------------------------------------------------------------
$compose = [IO.File]::ReadAllText((Join-Path $root 'docker-compose.yml'))
$exiges = @([regex]::Matches($compose, '\$\{([A-Z0-9_]+):\?') | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
if ($exiges.Count -eq 0) { Fail 'aucune variable ${NOM:?} dans docker-compose.yml' }
$srcPath = Join-Path $root 'deploy\install.ps1'
$lines = [IO.File]::ReadAllLines($srcPath)
$src = [IO.File]::ReadAllText($srcPath)
foreach ($k in $exiges) {
  if ($src -notmatch [regex]::Escape("(?m)^$k=")) { Fail "install.ps1 n'écrit pas $k" }
}
if ($src -notmatch [regex]::Escape('(?m)^HOST_AGENT_TOKEN=')) { Fail "install.ps1 n'écrit pas HOST_AGENT_TOKEN" }

$start = -1
$end = -1
for ($i = 0; $i -lt $lines.Length; $i++) {
  if ($start -lt 0 -and $lines[$i] -like 'function Gen(*') { $start = $i }
  if ($lines[$i] -like '*data\wireguard*') { $end = $i }
}
if ($start -lt 0 -or $end -le $start) { Fail 'bloc .env introuvable dans install.ps1' }
$block = ($lines[$start..$end] | Where-Object { $_ -notmatch 'Mot de passe admin' }) -join "`n"
$prelude = "function Say(`$m) { Write-Host `$m }`n"

$work = Join-Path $env:TEMP ('rtkc-env-' + [guid]::NewGuid().ToString('n'))
New-Item -ItemType Directory -Path $work | Out-Null
try {
  Copy-Item -LiteralPath (Join-Path $root '.env.example') -Destination (Join-Path $work '.env.example')
  $HubDir = $work
  $HttpPort = '8080'
  $CasterPort = '2101'
  Push-Location $work
  try {
    & ([scriptblock]::Create($prelude + $block))
  } finally {
    Pop-Location
  }
  $envPath = Join-Path $work '.env'
  if (-not (Test-Path -LiteralPath $envPath)) { Fail "install.ps1 n'a pas écrit de .env" }
  $raw = [IO.File]::ReadAllText($envPath)
  if ($raw.Contains("`r")) { Fail 'le .env écrit par install.ps1 contient des CR' }
  $map = @{}
  foreach ($line in [IO.File]::ReadAllLines($envPath)) {
    if ($line -match '^([A-Z0-9_]+)=(.*)$') { $map[$Matches[1]] = $Matches[2] }
  }
  foreach ($k in $exiges) {
    if ([string]::IsNullOrEmpty($map[$k])) { Fail "variable vide : $k" }
  }
  if ([string]::IsNullOrEmpty($map['HOST_AGENT_TOKEN'])) { Fail 'HOST_AGENT_TOKEN vide' }
  if ($map['WG_ENABLE'] -ne '0') { Fail 'WG_ENABLE devrait valoir 0 (pas de WireGuard sous Windows)' }
} finally {
  if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
}
Write-Host ("variables exigées présentes : " + ($exiges -join ', ') + ', HOST_AGENT_TOKEN')
Write-Host "essai Windows terminé (aucun Docker, aucun WireGuard)"
