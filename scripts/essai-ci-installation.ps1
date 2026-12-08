# SPDX-License-Identifier: AGPL-3.0-or-later
# Essai de scripts/ci-installation.ps1 (partie « fins de ligne »).
# Chaque cas fabrique un petit dépôt Git temporaire : copie de .gitattributes, du script, de
# docker-compose.yml, de .env.example et de deploy/install.ps1, plus des fichiers CRLF placés
# à différents endroits. Le vrai script y est lancé tel quel ; on vérifie son code de sortie
# et les fichiers qu'il signale.
# - Les fichiers de la copie du caster (caster/**, règle « caster/** -text -eol ») gardent
#   leurs CRLF voulus : acceptés.
# - Un fichier CRLF hors de caster/ couvert par eol=lf reste refusé, même dans un dossier
#   nommé caster plus bas dans l'arborescence, et même mêlé à des fichiers de caster/.
# - Sans la règle caster/** dans .gitattributes, les fichiers de caster/ sont refusés aussi.
# Les fichiers CRLF d'essai sont en .yaml et .auth : aucun fichier de ce type n'est à la racine
# du dépôt d'essai. Sous Linux (pwsh), un motif comme *.yml passé sans guillemets à git est
# développé par PowerShell dans le dossier courant (docker-compose.yml), ce que Windows ne fait pas.
#Requires -Version 5.1
$ErrorActionPreference = 'Stop'
$root = (git rev-parse --show-toplevel).Trim()
if (-not $env:TEMP) { $env:TEMP = [IO.Path]::GetTempPath() }
$ps = (Get-Process -Id $PID).Path

$script:echecs = 0
$script:total = 0

function Nouveau-Depot([bool]$regleCaster) {
  $d = Join-Path $env:TEMP ('essai-ci-installation-' + [guid]::NewGuid().ToString('n'))
  New-Item -ItemType Directory -Path $d | Out-Null
  foreach ($rel in @('scripts/ci-installation.ps1', 'docker-compose.yml', '.env.example', 'deploy/install.ps1')) {
    $dst = Join-Path $d $rel
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
    [IO.File]::WriteAllBytes($dst, [IO.File]::ReadAllBytes((Join-Path $root $rel)))
  }
  $attr = [IO.File]::ReadAllText((Join-Path $root '.gitattributes'))
  if (-not $regleCaster) {
    $avant = $attr
    $attr = [regex]::Replace($attr, '(?m)^caster/\*\* -text -eol\r?\n', '')
    if ($attr -eq $avant) { throw 'règle « caster/** -text -eol » absente de .gitattributes' }
  }
  [IO.File]::WriteAllText((Join-Path $d '.gitattributes'), $attr)
  Push-Location $d
  try { git init -q . 2>&1 | Out-Null } finally { Pop-Location }
  return $d
}

function Ecrire-Crlf($d, $rel) {
  $p = Join-Path $d $rel
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $p) | Out-Null
  [IO.File]::WriteAllText($p, "cle: valeur`r`nautre: ligne`r`n")
}

function Cas($nom, [bool]$regleCaster, [string[]]$crlf, [int]$codeAttendu, [string[]]$signales, [string[]]$nonSignales) {
  $script:total++
  $d = Nouveau-Depot $regleCaster
  try {
    foreach ($f in $crlf) { Ecrire-Crlf $d $f }
    Push-Location $d
    try {
      git -c core.autocrlf=false -c core.safecrlf=false add -A 2>&1 | Out-Null
      $sortie = (& $ps -NoProfile -ExecutionPolicy Bypass -File (Join-Path $d 'scripts/ci-installation.ps1') 2>&1 | Out-String)
      $code = $LASTEXITCODE
    } finally { Pop-Location }
    $raisons = @()
    if ($code -ne $codeAttendu) { $raisons += "code $code, attendu $codeAttendu" }
    foreach ($s in $signales) { if (-not ($sortie -match ('(?m)^' + [regex]::Escape($s) + '\s*$'))) { $raisons += "$s non signalé" } }
    foreach ($s in $nonSignales) { if ($sortie -match ('(?m)^' + [regex]::Escape($s) + '\s*$')) { $raisons += "$s signalé à tort" } }
    if ($raisons.Count -eq 0) {
      Write-Host "ok    $nom"
    } else {
      $script:echecs++
      Write-Host ("ÉCHEC $nom : " + ($raisons -join ' ; '))
      Write-Host ($sortie.TrimEnd())
    }
  } finally {
    Remove-Item -LiteralPath $d -Recurse -Force
  }
}

$c1 = 'caster/fuzz/graines/cr-final.yaml'
$c2 = 'caster/tests/donnees/fabriquees/config-crlf.yaml'
$c3 = 'caster/tests/donnees/fabriquees/comptes-joker.auth'

Cas 'sans aucun fichier CRLF : accepté' $true @() 0 @() @()
Cas 'fichiers CRLF de la copie du caster (caster/**) : acceptés' $true @($c1, $c2, $c3) 0 @() @($c1, $c2, $c3)
Cas 'fichier .yaml CRLF hors de caster/ : refusé' $true @('deploy/essai-crlf.yaml') 1 @('deploy/essai-crlf.yaml') @()
Cas 'fichier .auth CRLF hors de caster/ : refusé' $true @('deploy/caster/essai-crlf.auth') 1 @('deploy/caster/essai-crlf.auth') @()
Cas 'dossier caster/ plus bas dans l''arborescence : refusé' $true @('outils/caster/essai-crlf.yaml') 1 @('outils/caster/essai-crlf.yaml') @()
Cas 'nom qui commence par caster sans être caster/ : refusé' $true @('caster-essai/essai-crlf.yaml') 1 @('caster-essai/essai-crlf.yaml') @()
Cas 'caster/ et hors de caster/ mêlés : seul le second refusé' $true @($c1, 'deploy/essai-crlf.yaml') 1 @('deploy/essai-crlf.yaml') @($c1)
Cas 'sans la règle caster/** de .gitattributes : caster/ refusé aussi' $false @($c1) 1 @($c1) @()

Write-Host ("{0} cas, {1} échec(s)" -f $script:total, $script:echecs)
if ($script:echecs -gt 0) { exit 1 }
# Code explicite : le dernier cas laisse dans $LASTEXITCODE le code 1 attendu du script
# lancé, que la CI (shell: powershell) reprendrait sinon comme code de l'étape.
exit 0
