# Hub de RTK Community — installation locale sur Windows x64 (PowerShell 5.1 ou 7), pour essayer la pile
# complète (caster, back-office, QC, relais, PPP, SSR) avec Docker Desktop. La cible de
# production reste un serveur sous Debian 13 (deploy/install.sh) ; ce script sert aux essais sur un PC.
#
#   Set-ExecutionPolicy -Scope Process Bypass -Force
#   .\deploy\install.ps1                 # depuis un clone, ou :
#   irm https://raw.githubusercontent.com/rtk-community/rtkc-hub/main/deploy/install.ps1 | iex
#
# Étapes : winget → Git et Docker Desktop si absents ; clone (branche main) ; .env avec
# secrets générés, dont HOST_AGENT_TOKEN, ajouté aussi à un .env existant qui n'en a pas
# (WireGuard désactivé : pas de noyau Linux hôte) ; docker compose build + up ;
# attente de /health ; affichage de l'adresse et du mot de passe admin.
# Les fins de ligne LF des scripts et configurations des images sont imposées par .gitattributes
# (Git pour Windows extrait sinon en CRLF et les conteneurs redémarrent en boucle).
#
# Variables facultatives : $env:HUB_DIR (dossier, défaut $HOME\rtkc-hub), $env:HUB_HTTP_PORT
# (défaut 8080), $env:CASTER_PORT_PUBLIC (défaut 2101), $env:VBS=1 pour allumer la station virtuelle,
# $env:HUB_METEO='off' pour ne pas télécharger le serveur météo inclus, $env:HUB_VBS='off' pour ne pas
# installer le moteur du VBS (notés dans .env),
# $env:FRONTAL_SUBNET_PREFIX (trois octets, défaut 172.31.254) pour un essai à côté d'une autre
# pile : le réseau Docker « frontal » devient <préfixe>.0/29, et HUB_TRUSTED_PROXIES ainsi que
# HUB_FRONTAL_CHECK suivent l'adresse .2. Si .env existe déjà, HUB_TRUSTED_PROXIES n'est réécrit
# que lorsqu'il vaut encore l'ancien <préfixe>.2. Une valeur personnelle est conservée, et dite.

$ErrorActionPreference = 'Stop'
function Say($m) { Write-Host "==> $m" -ForegroundColor Cyan }
function Die($m) { Write-Host "ERREUR : $m" -ForegroundColor Red; exit 1 }
function Test-FrontalPrefix($p) {
  if ($p -notmatch '^([0-9]{1,3}\.){2}[0-9]{1,3}$') { return $false }
  $octets = @()
  foreach ($o in $p.Split('.')) {
    if ($o.Length -gt 1 -and $o.StartsWith('0')) { return $false }
    $n = 0
    if (-not [int]::TryParse($o, [ref]$n) -or $n -gt 255) { return $false }
    $octets += $n
  }
  # RFC 1918 seulement : 10/8, 172.16/12, 192.168/16. 8.8.8 créerait un /29 public.
  $prive = ($octets[0] -eq 10) -or ($octets[0] -eq 192 -and $octets[1] -eq 168) -or ($octets[0] -eq 172 -and $octets[1] -ge 16 -and $octets[1] -le 31)
  return $prive
}
function Get-EnvLine([string]$text, [string]$key) {
  if ($text -match "(?m)^$([regex]::Escape($key))=([^\r\n]*)") { return $Matches[1] }
  return $null
}
# Écrit le préfixe et les deux adresses de confiance qui en découlent (.2).
# Avec $keepTrusted, HUB_TRUSTED_PROXIES est réécrit s'il vaut encore <ancien préfixe>.2
# (172.31.254.2 si le préfixe était absent). Une autre valeur est conservée.
function Set-FrontalEnv([string]$text, [string]$prefix, [bool]$keepTrusted = $false) {
  $ancien = Get-EnvLine $text 'FRONTAL_SUBNET_PREFIX'
  if ([string]::IsNullOrWhiteSpace($ancien)) { $ancien = '172.31.254' }
  $proxiesActuels = Get-EnvLine $text 'HUB_TRUSTED_PROXIES'
  $nl = "`n"
  if ($text.Contains("`r`n")) { $nl = "`r`n" }
  if ($text -match '(?m)^FRONTAL_SUBNET_PREFIX=') {
    $text = $text -replace '(?m)^FRONTAL_SUBNET_PREFIX=.*', "FRONTAL_SUBNET_PREFIX=$prefix"
  } elseif ($text -match '(?m)^# FRONTAL_SUBNET_PREFIX=') {
    $text = $text -replace '(?m)^# FRONTAL_SUBNET_PREFIX=.*', "FRONTAL_SUBNET_PREFIX=$prefix"
  } else {
    $text = $text.TrimEnd() + $nl + "FRONTAL_SUBNET_PREFIX=$prefix"
  }
  $pairs = @(
    @{ Key = 'HUB_TRUSTED_PROXIES'; Value = "$prefix.2" },
    @{ Key = 'HUB_FRONTAL_CHECK'; Value = "$prefix.2:443" }
  )
  foreach ($pair in $pairs) {
    if ($keepTrusted -and $pair.Key -eq 'HUB_TRUSTED_PROXIES') {
      $historique = "$ancien.2"
      $nouveau = "$prefix.2"
      if (-not [string]::IsNullOrWhiteSpace($proxiesActuels) -and $proxiesActuels -ne $historique -and $proxiesActuels -ne $nouveau) {
        Say "HUB_TRUSTED_PROXIES conservé ($proxiesActuels) : valeur personnelle, pas mise à $nouveau"
        continue
      }
    }
    if ($text -match "(?m)^$($pair.Key)=") {
      $text = $text -replace "(?m)^$($pair.Key)=.*", "$($pair.Key)=$($pair.Value)"
    } else {
      $text = $text.TrimEnd() + $nl + "$($pair.Key)=$($pair.Value)"
    }
  }
  return $text
}

if (-not [Environment]::Is64BitOperatingSystem) { Die "Windows 64 bits requis" }
$HubDir  = if ($env:HUB_DIR) { $env:HUB_DIR } else { Join-Path $HOME 'rtkc-hub' }
$HttpPort = if ($env:HUB_HTTP_PORT) { $env:HUB_HTTP_PORT } else { '8080' }
$ChoixMeteo = "$($env:HUB_METEO)".ToLower()
if ($ChoixMeteo -notin '', 'auto', 'on', 'off', '1', '0') { Die "`$env:HUB_METEO : on, off ou vide" }
$ChoixVbs = "$($env:HUB_VBS)".ToLower()
if ($ChoixVbs -notin '', 'auto', 'on', 'off', '1', '0') { Die "`$env:HUB_VBS : on, off ou vide" }
$CasterPort = if ($env:CASTER_PORT_PUBLIC) { $env:CASTER_PORT_PUBLIC } else { '2101' }

# --- Outils --------------------------------------------------------------------------------
function Need($cmd, $wingetId) {
  if (Get-Command $cmd -ErrorAction SilentlyContinue) { return }
  if (-not (Get-Command winget -ErrorAction SilentlyContinue)) { Die "$cmd absent et winget indisponible : installer $wingetId à la main" }
  Say "Installation de $wingetId (winget)"
  winget install --id $wingetId -e --accept-source-agreements --accept-package-agreements | Out-Null
  $env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
  if (-not (Get-Command $cmd -ErrorAction SilentlyContinue)) { Die "$cmd introuvable après installation : rouvrir PowerShell et relancer" }
}
Need git    'Git.Git'
Need docker 'Docker.DockerDesktop'

Say "Vérification de Docker Desktop"
$ok = $false
for ($i = 0; $i -lt 30; $i++) {
  try { docker info 2>$null | Out-Null; if ($LASTEXITCODE -eq 0) { $ok = $true; break } } catch {}
  if ($i -eq 0) {
    $dd = "$env:ProgramFiles\Docker\Docker\Docker Desktop.exe"
    if (Test-Path $dd) { Start-Process $dd | Out-Null; Say "Démarrage de Docker Desktop…" }
  }
  Start-Sleep -Seconds 5
}
if (-not $ok) { Die "Docker Desktop ne répond pas (le démarrer, accepter les conditions, puis relancer)" }
docker compose version | Out-Null
if ($LASTEXITCODE -ne 0) { Die "docker compose indisponible" }

# --- Dépôt ---------------------------------------------------------------------------------
if (Test-Path (Join-Path $HubDir 'docker-compose.yml')) {
  Say "Dépôt existant : $HubDir (git pull)"
  git -C $HubDir pull --ff-only
} else {
  Say "Clonage dans $HubDir (branche main)"
  git clone --branch main https://github.com/rtk-community/rtkc-hub $HubDir
}
Set-Location $HubDir

# --- .env ----------------------------------------------------------------------------------
function Gen($n) {
  $chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789'
  $bytes = New-Object byte[] $n
  [System.Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($bytes)
  -join ($bytes | ForEach-Object { $chars[$_ % $chars.Length] })
}
if (-not (Test-Path '.env')) {
  Say "Création de .env (secrets générés)"
  $admin = Gen 20
  $envText = Get-Content '.env.example' -Raw
  $envText = $envText -replace '(?m)^DB_PASSWORD=.*',        "DB_PASSWORD=$(Gen 32)"
  $envText = $envText -replace '(?m)^MAPI_PASSWORD=.*',      "MAPI_PASSWORD=$(Gen 32)"
  $envText = $envText -replace '(?m)^JWT_SECRET=.*',         "JWT_SECRET=$(Gen 48)"
  $envText = $envText -replace '(?m)^ADMIN_PASSWORD=.*',     "ADMIN_PASSWORD=$admin"
  $envText = $envText -replace '(?m)^HOST_AGENT_TOKEN=.*',   "HOST_AGENT_TOKEN=$(Gen 40)"
  $envText = $envText -replace '(?m)^HUB_HTTP_PORT=.*',      "HUB_HTTP_PORT=$HttpPort"
  $envText = $envText -replace '(?m)^CASTER_PORT_PUBLIC=.*', "CASTER_PORT_PUBLIC=$CasterPort"
  # Pas de WireGuard hôte sous Windows : tunnel désactivé.
  $envText = $envText -replace '(?m)^WG_ENABLE=.*',          'WG_ENABLE=0'
  if ($env:VBS -eq '1') {
    $envText = $envText -replace '(?m)^VBS_ENABLE=.*',       'VBS_ENABLE=1'
  }
  if ($env:FRONTAL_SUBNET_PREFIX) {
    if (-not (Test-FrontalPrefix $env:FRONTAL_SUBNET_PREFIX)) {
      Die "FRONTAL_SUBNET_PREFIX invalide (trois octets privés RFC 1918, ex. 172.31.254)"
    }
    $envText = Set-FrontalEnv $envText $env:FRONTAL_SUBNET_PREFIX
    Say "Réseau frontal : $($env:FRONTAL_SUBNET_PREFIX).0/29 (confiance $($env:FRONTAL_SUBNET_PREFIX).2)"
  }
  [IO.File]::WriteAllText((Join-Path $HubDir '.env'), $envText, (New-Object Text.UTF8Encoding $false))
  Write-Host "Mot de passe admin : $admin" -ForegroundColor Yellow
} else {
  Say ".env existant conservé"
  # Comme install.sh : jeton de l'agent hôte ajouté s'il manque ou s'il est vide.
  $envPath = Join-Path $HubDir '.env'
  $envText = [IO.File]::ReadAllText($envPath)
  $changed = $false
  if ($envText -notmatch '(?m)^HOST_AGENT_TOKEN=[^\r\n]') {
    Say "Ajout de HOST_AGENT_TOKEN à .env"
    $envText = $envText -replace '(?m)^HOST_AGENT_TOKEN=\r?(\n|$)', ''
    if ($envText.Length -gt 0 -and -not $envText.EndsWith("`n")) { $envText += "`n" }
    $envText += "HOST_AGENT_TOKEN=$(Gen 40)`n"
    $changed = $true
  }
  if ($env:FRONTAL_SUBNET_PREFIX) {
    if (-not (Test-FrontalPrefix $env:FRONTAL_SUBNET_PREFIX)) {
      Die "FRONTAL_SUBNET_PREFIX invalide (trois octets privés RFC 1918, ex. 172.31.254)"
    }
    $envText = Set-FrontalEnv $envText $env:FRONTAL_SUBNET_PREFIX $true
    $confiance = Get-EnvLine $envText 'HUB_TRUSTED_PROXIES'
    Say "Réseau frontal : $($env:FRONTAL_SUBNET_PREFIX).0/29 (confiance $confiance)"
    $changed = $true
  }
  if ($changed) {
    [IO.File]::WriteAllText($envPath, $envText, (New-Object Text.UTF8Encoding $false))
  }
}
# Serveur météo et moteur du VBS refusés ou demandés par $env:HUB_METEO et $env:HUB_VBS : notés dans .env, nouveau
# ou déjà là.
foreach ($note in @(@('HUB_METEO', $ChoixMeteo), @('HUB_VBS', $ChoixVbs))) {
  $nom, $valeur = $note
  if (-not $valeur) { continue }
  $envPath = Join-Path $HubDir '.env'
  $envText = [IO.File]::ReadAllText($envPath)
  if ($envText -match "(?m)^$nom=") {
    $envText = $envText -replace "(?m)^$nom=[^\r\n]*", "$nom=$valeur"
  } else {
    if ($envText.Length -gt 0 -and -not $envText.EndsWith("`n")) { $envText += "`n" }
    $envText += "$nom=$valeur`n"
  }
  [IO.File]::WriteAllText($envPath, $envText, (New-Object Text.UTF8Encoding $false))
}
New-Item -ItemType Directory -Force -Path 'data\wireguard', 'backups' | Out-Null

# --- Construction et démarrage ---------------------------------------------------------------
Say "Construction des images (15 à 30 min la première fois)"
$env:DOCKER_BUILDKIT = '1'
docker compose build
if ($LASTEXITCODE -ne 0) { Die "construction des images" }
Say "Démarrage"
docker compose up -d
if ($LASTEXITCODE -ne 0) { Die "docker compose up" }

Say "Attente du back-office"
$up = $false
for ($i = 0; $i -lt 60; $i++) {
  try {
    $r = Invoke-WebRequest -UseBasicParsing "http://127.0.0.1:$HttpPort/health" -TimeoutSec 3
    if ($r.StatusCode -eq 200) { $up = $true; break }
  } catch {}
  Start-Sleep -Seconds 3
}
if (-not $up) { Write-Host "Le back-office ne répond pas encore : docker compose logs -f backoffice" -ForegroundColor Yellow }
else {
  # Le compte « admin » existe : son mot de passe quitte .env (affiché une seule fois plus haut ;
  # oublié : docker compose exec backoffice hubctl reset-password admin).
  $envNow = Get-Content '.env' -Raw
  Set-Content '.env' ($envNow -replace '(?m)^ADMIN_PASSWORD=.*', 'ADMIN_PASSWORD=') -NoNewline
  Write-Host ""
  Write-Host "Hub de RTK Community prêt : http://127.0.0.1:$HttpPort  (compte admin)" -ForegroundColor Green
  Write-Host "Caster NTRIP : 127.0.0.1:$CasterPort"
  Write-Host "Essai sans matériel : docker compose exec backoffice gnss-sim world caster 2101 SIM0 <mdp> ssr=SSRA00SIM0:<mdp0>"
  Write-Host "Journaux : docker compose logs -f ; arrêt : docker compose --profile meteo-inclus --profile vbs-moteur down"
}

# Serveur météo inclus : téléchargé et lancé à part, une fois le hub démarré, d'après HUB_METEO dans .env (mêmes
# règles que deploy/serveur-meteo.sh). La météo reste éteinte dans le hub ; sans ce serveur, le hub marche.
function Install-Meteo {
  $ligne = Select-String -Path '.env' -Pattern '^HUB_METEO=([^#]*)' | Select-Object -Last 1
  $choix = if ($ligne) { $ligne.Matches[0].Groups[1].Value.Trim().Trim('"', "'").ToLower() } else { '' }
  $compose = @('compose', '--profile', 'meteo-inclus')
  $retirer = 'docker compose --profile meteo-inclus rm -sf open-meteo >nul 2>&1'
  if ($choix -in 'off', '0') {
    cmd /c $retirer
    return "Serveur météo refusé (HUB_METEO=off dans .env)."
  }
  if ($choix -notin '', 'auto', 'on', '1') { return "HUB_METEO=$choix n'est pas compris (on, off ou vide) : le serveur météo n'est pas lancé." }
  if ($choix -in '', 'auto') {
    $infos = "$(docker info --format '{{.Architecture}} {{.MemTotal}}')".Split(' ')
    if ($infos[0] -notin 'x86_64', 'amd64') { cmd /c $retirer; return "Serveur météo non lancé : pas encore essayé sur cette sorte de machine ($($infos[0])). HUB_METEO=on dans .env pour l'essayer." }
    if ([int64]$infos[1] -lt 1843200000) { cmd /c $retirer; return "Serveur météo non lancé : moins de 1,8 Go de mémoire pour Docker. HUB_METEO=on dans .env pour l'essayer." }
    cmd /c "docker compose exec -T db grep -qw avx2 /proc/cpuinfo >nul 2>&1"
    if ($LASTEXITCODE -ne 0) { cmd /c $retirer; return "Serveur météo non lancé : le processeur n'a pas les instructions AVX2 qu'il demande. HUB_METEO=on dans .env pour l'essayer." }
  }
  $prise = Start-Process docker -ArgumentList ($compose + 'pull', '-q', 'open-meteo') -NoNewWindow -PassThru
  if (-not $prise.WaitForExit(900000)) { Stop-Process -Id $prise.Id -Force -ErrorAction SilentlyContinue }
  $image = docker @compose config --images open-meteo | Select-Object -First 1
  cmd /c "docker image inspect $image >nul 2>&1"
  if ($LASTEXITCODE -ne 0) { return "Le serveur météo n'a pas pu être installé. Pour réessayer : docker compose --profile meteo-inclus up -d open-meteo" }
  docker @compose up -d --no-deps open-meteo | Out-Null
  if ($LASTEXITCODE -ne 0) { return "Le serveur météo n'a pas pu être lancé. Le hub marche sans lui." }
  return "Serveur météo lancé. La météo reste éteinte tant qu'un administrateur ne l'allume pas (Réseau > Météo et ionosphère)."
}
if ($up) {
  Say "Serveur météo (facultatif)"
  Write-Host (Install-Meteo)
}

# Moteur du VBS : construit et lancé à part, une fois le hub démarré, d'après HUB_VBS dans .env (mêmes règles que
# deploy/vbsd/installer.sh). Il reste éteint tant que le VBS n'est pas allumé dans Vigie ; sans lui, le hub marche.
function Install-Vbs {
  $ligne = Select-String -Path '.env' -Pattern '^HUB_VBS=([^#]*)' | Select-Object -Last 1
  $choix = if ($ligne) { $ligne.Matches[0].Groups[1].Value.Trim().Trim('"', "'").ToLower() } else { '' }
  $compose = @('compose', '--profile', 'vbs-moteur')
  if ($choix -in 'off', '0') {
    cmd /c 'docker compose --profile vbs-moteur rm -sf vbsd >nul 2>&1'
    cmd /c 'docker image inspect rtkc-hub/vbsd:local >nul 2>&1'
    if ($LASTEXITCODE -eq 0) {
      cmd /c 'docker compose --profile vbs-moteur run --rm --no-deps -T --entrypoint rm vbsd -f /var/lib/vbs/bin/moteur-etat.json >nul 2>&1 <nul'
      cmd /c 'docker compose --profile vbs-moteur run --rm --no-deps -T --entrypoint rm vbsd-programme -f /programme/vbsd >nul 2>&1 <nul'
    }
    return "Moteur du VBS refusé (HUB_VBS=off dans .env). Si le VBS est allumé dans Vigie, l'y éteindre aussi."
  }
  if ($choix -notin '', 'auto', 'on', '1') { return "HUB_VBS=$choix n'est pas compris (on, off ou vide) : le moteur du VBS n'est pas touché." }
  $voulu = Select-String -Path '.env' -Pattern '^(VBS_ENABLE=1|COMPOSE_PROFILES=(.*[,"''])?vbs([,"'' ]|$))' -Quiet
  $garde = $voulu -or (docker @compose ps -aq vbsd)
  if ($choix -in '', 'auto' -and -not $garde) {
    $infos = "$(docker info --format '{{.Architecture}} {{.MemTotal}}')".Split(' ')
    if ($infos[0] -notin 'x86_64', 'amd64', 'aarch64', 'arm64') { return "Moteur du VBS non installé : pas essayé sur cette sorte de machine ($($infos[0])). HUB_VBS=on dans .env pour l'essayer." }
    if ([int64]$infos[1] -lt 1843200000) { return "Moteur du VBS non installé : moins de 1,8 Go de mémoire pour Docker. HUB_VBS=on dans .env pour l'essayer." }
  }
  docker @compose build -q vbsd | Out-Null
  if ($LASTEXITCODE -ne 0) { return "Le moteur du VBS n'a pas pu être installé. Le hub marche sans lui. Pour réessayer : docker compose --profile vbs-moteur up -d vbsd" }
  cmd /c 'docker compose --profile vbs-moteur run --rm --no-deps -T vbsd-programme >nul 2>&1 <nul'
  if ($LASTEXITCODE -ne 0) { Write-Host "Le programme du moteur du VBS n'a pas pu être posé pour le hub : Vigie peut le dire absent. Relancer ce script." }
  docker @compose up -d --no-deps vbsd | Out-Null
  if ($LASTEXITCODE -ne 0) { return "Le moteur du VBS n'a pas pu être lancé. Le hub marche sans lui." }
  if ($garde) { return "Moteur du VBS à jour. Il garde le réglage de Vigie, allumé ou éteint (Réseau > NEAR et VBS > VBS)." }
  return "Moteur du VBS installé. Il ne tourne que si un administrateur a allumé le VBS (Réseau > NEAR et VBS > VBS)."
}
if ($up) {
  Say "Moteur du VBS (facultatif, à compiler)"
  Write-Host (Install-Vbs)
}
