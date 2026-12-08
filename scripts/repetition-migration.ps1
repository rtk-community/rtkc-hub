# Répétition des migrations sous Windows. Même rôle que repetition-migration.sh :
# un PostgreSQL jetable, aucun port publié, la sauvegarde n'est pas affichée.
# Git pour Windows fournit le bash qui exécute le script (une seule logique).
#
#   .\scripts\repetition-migration.ps1 chemin\vers\hub.sql.gz
#   .\scripts\repetition-migration.ps1 chemin\vers\hub.sql.gz main
#   .\scripts\repetition-migration.ps1 --factice 46

$ErrorActionPreference = 'Stop'
$bash = "$env:ProgramFiles\Git\bin\bash.exe"
if (-not (Test-Path $bash)) {
  Write-Host "Git Bash est introuvable ($bash). Installez Git pour Windows, ou lancez scripts/repetition-migration.sh." -ForegroundColor Red
  exit 2
}
$script = Join-Path $PSScriptRoot 'repetition-migration.sh'
if (-not (Test-Path $script)) {
  Write-Host "script introuvable : $script" -ForegroundColor Red
  exit 2
}
$ErrorActionPreference = 'Continue'
& $bash $script @args
exit $LASTEXITCODE
