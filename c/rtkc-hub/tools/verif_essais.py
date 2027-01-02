"""Les essais d'intégration du hub Rust (crates/hub/tests/), rejoués en boîte noire par
tools/verif_integration.py contre le hub Rust et contre le hub C.

Chaque fonction `@essai(fichier, fonction)` reprend UN essai Rust, dans l'ordre de ses requêtes.
`e.v('#k', condition, description)` refait la k-ième vérification de cet essai (clés de
« verif_integration.py inventaire ») ; `e.v('aide#k', …)` celle d'une fonction d'aide du même
fichier. Les essais Rust appellent le routeur dans leur propre processus, avec une configuration
fabriquée et des pairs simulés ; ici ce sont les vrais programmes, configurés par leurs variables
d'environnement, joints depuis l'adresse réelle du pair. Les adaptations sont dites à chaque
essai ; ce qui ne concerne pas le hub est classé dans SANS_OBJET, avec sa raison.

Règle : si le hub C répond autrement que le hub Rust, c'est le C qu'on corrige. Aucune
vérification n'est affaiblie pour passer.
"""
import base64
import hashlib
import json
import secrets
import subprocess
import time
import uuid

import verif_cadre as cadre
from verif_cadre import Abandon, Brute, Session

ESSAIS = []


def essai(fichier, fonction):
    def deco(f):
        ESSAIS.append((fichier, fonction, f))
        return f
    return deco


# Colonnes et clés tirées au hasard par chaque hub (ou par le client Station du pilote, de chaque
# côté) : masquées dans la comparaison des bases, comme au banc (scénario « appairage »).
REGLES_BASES = {
    'colonnes_masquees': {
        'station_tokens': {'token_id': 'aleatoire', 'secret_hash': 'prefixe_phc'},
        'pairing_requests': {'id': 'aleatoire', 'hub_nonce': 'aleatoire', 'code': 'aleatoire',
                             'token': 'aleatoire', 'token_id': 'aleatoire', 'station_pub': 'cle_du_pilote',
                             'commitment': 'alea_du_pilote', 'station_nonce': 'alea_du_pilote',
                             'ca_fp': 'empreinte_de_l_ac_du_hub'},
        'bases': {'source_password': 'aleatoire'},
        'rover_devices': {'id': 'aleatoire', 'token_hash': 'prefixe_phc', 'ntrip_user_hash': 'aleatoire'},
        'ppk_jobs': {'id': 'aleatoire', 'device_id': 'aleatoire'},
        'rover_events': {'device_id': 'aleatoire'},
        # Signature d'une version : Ed25519 sur un manifeste qui porte l'heure et l'identité du hub.
        'update_releases': {'signature': 'aleatoire'},
    },
    'masques_regex': {
        'pairing_requests': {'links': [r'^(st1\.[A-Za-z0-9]{12}\.[A-Za-z0-9]{32}|[A-Za-z0-9]{12})$', '<aleatoire>']},
        # alerts.key : la règle commune du banc (clés qui portent l'heure) et, en plus, l'identifiant
        # tiré au hasard d'une demande d'appairage (une seule règle par colonne : les deux ensemble).
        'alerts': {'key': [r'^(securite:(?:reinitialisation:\d+|reinitialisation-locale:\d+|admin|admin-nouvelle-adresse:\d+:[0-9a-f:.]+x|version-station)|watch:action:[^:]+|'
                           r'base:state:[^:]+:[a-z]+|pairing(?:-auto)?):(?:\d+|pr1\.[A-Za-z0-9]{12})$', r'\1:<volatile>']},
    },
    'cles_json_masquees': {
        'moderation_log': {'details': ['token_id', 'id']},
        'alerts': {'data': ['id']},
        'station_events': {'data': ['alert']},
        'update_releases': {'manifest': ['published_at_utc', 'hub_instance_id']},
        # Réponse gardée pour le rejeu idempotent : elle porte l'heure du hub.
        'station_idempotency': {'response': ['accepted_at_utc']},
    },
}

# ----------------------------------------------------------------------------- sans objet

STATION = ('essai de la Station face à un hub scripté (`faux_hub`) : aucun hub réel n\'y répond ; '
           'il se rejoue à l\'étape 3 (Station C et hub C)')
PREPARATION = ('préparation propre à l\'essai Rust (serveur PostgreSQL, port ou configuration de l\'essai) ; '
               'ici : banc.py preparer et le lancement des hubs par le pilote, qui échoue s\'il manque quelque chose')
FONCTION_STATION = ('fonction ou état de la Station elle-même (station-core : texte du refus, état de la liaison, '
                    'journal des échanges, écriture de ses réglages), sans échange de plus avec le hub ; à l\'étape 3')
SCRIPT = 'valeur ou compteur propre au hub scripté de l\'essai (`faux_hub`), sans équivalent sur un hub réel'
SANS_OBJET = [
    # (motif de clé, raison). Le premier motif qui convient donne la raison.
    (r'^liaison_station::(appairage_nominal_meme_code_des_deux_cotes|la_station_abandonne_si_le_code_du_hub_n_est_pas_le_sien|'
     r'la_station_ne_revele_rien_a_une_machine_intercalee|la_station_refuse_une_ac_ou_un_code_changes_en_cours_de_route|'
     r'annuler_sur_la_station_previent_le_hub|hub_sature_la_station_dit_quoi_faire|'
     r'tunnel_coupe_la_station_diffuse_toujours_puis_se_relie_seule|'
     r'liaison_signale_un_certificat_etranger_sans_cesser_de_diffuser|'
     r'hub_coupe_puis_relance_la_station_ouvre_une_connexion_neuve)#', STATION),
    (r'^liaison_station::la_station_refuse_un_certificat_etranger_a_l_ac_enregistree#4$', SCRIPT),
    (r'^liaison_station::la_station_refuse_un_certificat_etranger_a_l_ac_enregistree#(6|7|8|11|12)$', FONCTION_STATION),
    (r'^liaison_station::appairage_complet_puis_etat_de_la_station_vu_du_hub#39$', FONCTION_STATION),
    (r'^liaison_station::base_tout_juste_reliee_sans_flux_analyse_la_station_se_dit_reliee#4$', FONCTION_STATION),
    (r'^liaison_station::la_station_trouve_le_hub_sans_connaitre_le_port#[6789]$',
     'recherche du hub par la Station quand rien ne répond, et découverte sur le réseau local (`discover_in`) : '
     'fonctions de la Station ; l\'annonce du hub qu\'elles lisent est vérifiée par #1 à #5 ; à l\'étape 3'),
    (r'^liaison_station::trois_recepteurs_une_demarche_trois_bases_sans_saisie#(1|2|19|2[0-5])$',
     'ce que la Station propose (`proposed_mountpoint`, `request_extra`) puis écrit dans ses réglages '
     '(`paired_change`, `settings::rewrite`) : fonctions de la Station ; le corps de la demande est repris tel '
     'quel par le pilote, et ce que le hub remet est vérifié par #11 à #18 ; à l\'étape 3'),
    (r'^securite_comptes::banc#1$', PREPARATION),
    (r'^liaison_station::(start|start~2|start~3|start~4|station_reliee|station_locale|wait_for)#', PREPARATION),
    (r'^audit_exterieur::f06_journal_ppk_forge_refuse#[45]$',
     'décodeur brut `ppk::decode` (archive de la base) : fonction sans route HTTP propre ; son équivalence est '
     'prouvée fonction contre fonction par l\'oracle (tools/compare_gnss.py, `make compare-gnss`)'),
    (r'^audit_exterieur::f06_journal_ordinaire_accepte_et_trop_long_refuse#[24]$',
     'nombre d\'époques décodées : le service PPK ne le rend qu\'en fin de calcul (archive de la base '
     'nécessaire) ; `ppk::decode_bounded` est comparé époque par époque par l\'oracle (tools/compare_gnss.py)'),
    (r'^flotte_empreinte::', 'simulateur de flotte (`sim_flotte`) contre son propre faux caster : outil '
                             'd\'essai de charge, jamais porté en C, aucun hub dans l\'essai'),
]


def sans_objet(cle):
    import re
    for motif, raison in SANS_OBJET:
        if re.search(motif, cle):
            return raison
    return None


# ----------------------------------------------------------------------------- audit_exterieur.rs
#
# `state(auth_off)` de l'essai : HUB_TLS_ADMIN=open, tunnel 10.88.0, réseaux Docker 172.17.0.0/16 et
# 172.31.254.0/29, base injoignable. Ici : hub réel lancé dans le faux conteneur Docker (réseaux
# lus dans /proc/net/route), droits de la base retirés après le démarrage.

def hub_audit(e, auth_off, nom='hub', **kw):
    env = {'HUB_AUTH': 'off' if auth_off else 'on', 'WG_ENABLE': '1'}
    env.update(kw.pop('env', {}))
    return e.hub(nom, env=env, conteneur=True, sans_base=kw.pop('sans_base', True), **kw)


@essai('audit_exterieur', 'f01_sans_connexion_seul_le_reseau_local_declare_est_administrateur')
def f01(e):
    # L'essai Rust appelle l'extracteur AuthUser (uri /updates/releases). Ici : GET /api/v1/me,
    # route protégée par le même extracteur et qui rend le compte reconnu sans lire la base.
    h = hub_audit(e, True)
    for pair, relais in [('172.17.0.1', None), ('10.88.0.7', None), ('172.31.254.2', '203.0.113.9'),
                         ('172.17.0.1', '203.0.113.9'), ('10.88.0.7', '192.168.1.50'),
                         ('192.168.1.50', '203.0.113.9')]:
        r = e.http(h, 'GET', '/api/v1/me', pair=pair, entetes={'X-Forwarded-For': relais} if relais else None)
        e.v('#1', r.statut == 401, 'GET /me depuis la passerelle Docker, le tunnel, le frontal ou un relais non '
            'déclaré : 401', f'{pair} ({relais}) : {r.statut}')
    r = e.http(h, 'GET', '/api/v1/me', pair='192.168.1.50')
    e.v('#2', r.statut == 200, 'GET /me depuis le réseau local déclaré, en direct : 200', r.statut)
    e.v('#3', (r.g('username'), r.g('role')) == ('développement', 'admin'),
        'compte rendu : « développement » (DEV_USER), administrateur', r.j)
    r = e.http(h, 'GET', '/api/v1/me', pair='203.0.113.9')
    e.v('#4', r.statut == 401, 'GET /me depuis une adresse publique : 401', r.statut)


@essai('audit_exterieur', 'f04_frontal_public_et_sans_connexion_refuses')
def f04(e):
    h = hub_audit(e, True)
    r = e.http(h, 'GET', '/api/v1/rover/devices', pair='172.31.254.2', entetes={'X-Forwarded-For': '203.0.113.9'})
    e.v('#1', r.statut == 401, 'GET /rover/devices par le frontal (relais) en mode sans connexion : 401', r.statut)
    # config::auth_off_refusal : le programme refuse de démarrer avec HUB_AUTH=off et le profil public.
    for k, auth_off, demarre in (('#2', True, False), ('#3', False, True)):
        x = e.hub(f'profil-public-{"sans" if auth_off else "avec"}-connexion',
                  env={'HUB_AUTH': 'off' if auth_off else 'on', 'COMPOSE_PROFILES': 'public'}, doit_demarrer=False)
        vivant = x.p.poll() is None
        texte = '' if vivant else x.texte_journal()
        e.note(f'démarrage avec le profil public, HUB_AUTH={"off" if auth_off else "on"}',
               {'démarre': vivant, 'refus dit': 'HUB_AUTH=off refusé' in texte, 'code': x.p.poll()})
        if demarre:
            e.v(k, vivant, 'profil public avec connexion : le hub démarre', texte[-300:])
        else:
            e.v(k, not vivant and 'HUB_AUTH=off refusé' in texte,
                'HUB_AUTH=off avec le profil public : le hub refuse de démarrer et dit pourquoi', texte[-300:])


@essai('audit_exterieur', 'f02_une_page_web_etrangere_ne_pilote_plus_le_hub')
def f02(e):
    h = hub_audit(e, True)
    etranger = 'https://site-quelconque.example'
    r = e.http(h, 'GET', '/api/v1/me', entetes={'Host': 'site-quelconque.example'})
    e.v('#1', r.statut == 403, 'Host étranger (réassociation DNS) : 403', r.statut)
    e.v('#2', r.g('code') == 'host_refused', 'code « host_refused »', r.j)
    r = e.http(h, 'GET', '/api/v1/me', entetes={'Origin': etranger})
    e.v('#3', r.h('access-control-allow-origin') is None, 'lecture d\'une page étrangère : pas d\'en-tête CORS', r.entetes)
    r = e.http(h, 'OPTIONS', '/api/v1/updates/releases/upload',
               entetes={'Origin': etranger, 'Access-Control-Request-Method': 'POST',
                        'Access-Control-Request-Headers': 'x-version,content-type'})
    e.v('#4', r.h('access-control-allow-origin') is None, 'pré-contrôle d\'un envoi de binaire : pas d\'origine autorisée', r.entetes)
    e.v('#5', r.h('access-control-allow-headers') is None, 'pré-contrôle : pas d\'en-têtes autorisés', r.entetes)
    for origine, fetch in ((etranger, None), ('null', None), (None, 'cross-site')):
        t = {}
        if origine:
            t['Origin'] = origine
        if fetch:
            t['Sec-Fetch-Site'] = fetch
        r = e.http(h, 'POST', '/api/v1/caster/reload', entetes=t)
        e.v('#6', r.statut == 403, 'écriture d\'une page étrangère (Origin étrangère, « null », Sec-Fetch-Site) : 403',
            f'{origine} {fetch} : {r.statut}')
        e.v('#7', r.g('code') == 'origin_refused', 'code « origin_refused »', r.j)
    r = e.http(h, 'GET', '/api/v1/ws', entetes={'Origin': etranger, 'Upgrade': 'websocket', 'Connection': 'upgrade',
                                               'Sec-WebSocket-Version': '13',
                                               'Sec-WebSocket-Key': 'dGhlIHNhbXBsZSBub25jZQ=='})
    e.v('#8', r.statut == 403, 'WebSocket ouvert par une page étrangère : 403', r.statut)
    r = e.http(h, 'POST', '/api/v1/auth/login', entetes={'Origin': f'http://127.0.0.1:{h.port}'},
               json={'username': 'x', 'password': 'y'})
    e.v('#9', r.statut not in (0, 403), 'la page du hub lui-même écrit toujours (même origine) : pas de 403', r.statut)
    h2 = hub_audit(e, False, 'avec-connexion')
    r = e.http(h2, 'OPTIONS', '/api/v1/rover/ws-ticket',
               entetes={'Origin': etranger, 'Access-Control-Request-Method': 'POST',
                        'Access-Control-Request-Headers': 'authorization'})
    e.v('#10', 200 <= r.statut < 300, 'avec connexion, pré-contrôle de l\'API publique des rovers : succès', r.statut)
    e.v('#11', r.h('access-control-allow-origin') == '*', 'CORS de l\'API des rovers : « * »', r.entetes)


def accueil_voulu():
    """Écart voulu de « / » (hub C : 302 vers l'accueil Vigie ; hub Rust : ancien back-office),
    déclaré une seule fois pour le banc et pour cette vérification : banc/ecarts_c.json, rubrique
    « requetes », entrée « interface (index.html) »."""
    ec = json.loads((cadre.banc.ECARTS_C).read_text(encoding='utf-8'))
    for x in ec.get('requetes', ()):
        if 'interface (index.html)' in x.get('requetes', ()):
            return x
    raise Abandon('banc/ecarts_c.json : écart voulu « interface (index.html) » introuvable')


@essai('audit_exterieur', 'f05_connexion_avec_quota')
def f05(e):
    h = hub_audit(e, False)
    codes = [e.http(h, 'POST', '/api/v1/auth/login', json={'username': 'admin', 'password': f'essai-{i}'}).statut
             for i in range(15)]
    e.v('#1', 429 in codes and codes.index(429) <= 11, 'quota de connexion par adresse : 429 au plus tard au 12e essai', codes)
    dernier = 0
    for i in range(11):
        dernier = e.http(h, 'POST', '/api/v1/register', json={'mountpoint': f'AUDIT{i}', 'lat': 45.0, 'lon': 5.0}).statut
    e.v('#2', dernier == 429, '/register : 429 à la onzième demande de la même adresse', dernier)


def journal_rover(e, nom, secondes, pas):
    """Journal RTCM 3 d'un rover simulé (mh-gnss rover, port C du moteur), le même pour les deux
    hubs. Début : il y a trois heures, à l'heure ronde, tiré une fois par passage et partagé (pil.ports,
    figé avec la référence du Rust) : au rejeu d'une référence figée, le hub C reçoit les mêmes octets
    que le Rust au gel (taille du journal et empreinte du dépôt comparées)."""
    d = e.pil.dossier / 'journaux'
    d.mkdir(exist_ok=True)
    f = d / f'{nom}.rtcm3'
    if not f.exists():
        t0 = int(e.pil.ports.setdefault('t0-journaux', (int(time.time()) // 3600 - 3) * 3600))
        subprocess.run([str(cadre.BUILD / 'mh-gnss'), 'rover', str(f), str(t0), str(secondes), str(pas), '7', '9',
                        '45.0', '3.0', '300.0', '0', '0'], check=True, timeout=600,
                       env={'ASAN_OPTIONS': cadre.asan_decalage('detect_leaks=1'), **cadre.env_decalage()})
    return f.read_bytes()


BASE_PPK = ("INSERT INTO bases (mountpoint, origin, state, identifier, country, network, lat, lon, ref_x, ref_y, "
            "ref_z, ref_source, ref_frame, receiver) VALUES ('CT01', 'local', 'active', 'Ct01', 'FRA', '', 45.0, "
            "3.0, 4511611.51887119, 236443.54069182766, 4487560.540900275, 'rtcm1005', 'ITRF2020', "
            "'{\"antenna\": \"TRM57971.00     NONE\", \"receiver\": \"SEPT POLARX5\"}')")


def calcul_ppk(e, h, rv, journal, n):
    """Dépose un journal (POST /rover/ppk) et attend la fin du calcul. Rend (réponse du dépôt,
    état final du calcul)."""
    r = e.http(h, 'POST', '/api/v1/rover/ppk?mountpoint=CT01', jeton=rv, corps=journal,
               entetes={'Content-Type': 'application/octet-stream',
                        'Idempotency-Key': f'11111111-2222-4333-8444-{n:012d}'},
               masques=('job_id', 'id', 'positions_url'), delai=120)
    job = r.g('job_id') or r.g('id')
    fin = time.time() + 600
    etat = None
    while job and time.time() < fin:
        etat = e.http(h, 'GET', f'/api/v1/rover/ppk/{job}', jeton=rv, relever=False)
        if etat.g('state') not in ('queued', 'running'):
            break
        time.sleep(0.5)
    if job:
        etat = e.http(h, 'GET', f'/api/v1/rover/ppk/{job}', jeton=rv, nom=f'état final du calcul PPK {n}',
                      masques=('job_id', 'id', 'positions_url'))
    return r, etat


def hub_ppk(e):
    h = e.hub(sql=[BASE_PPK], env={'HUB_ARCHIVE_DAYS': '30'})
    r = e.http(h, 'POST', '/api/v1/auth/login', json={'username': 'admin', 'password': e.st['admin_password']})
    r = e.http(h, 'POST', '/api/v1/rover/devices', jeton=r.g('token'), json={'name': 'engin'},
               masques=('id', 'user', 'password'))
    return h, r.g('token')


def mesurer_journal(mode):
    cmd = [str(cadre.BUILD / 'integration-ppk'), mode]
    lignes = subprocess.run(cmd, check=True, text=True, stdout=subprocess.PIPE, timeout=120).stdout
    nombre, duree = lignes.split()
    return int(nombre), float(duree)


@essai('audit_exterieur', 'f06_journal_ppk_forge_refuse')
def f06_forge(e):
    # L'essai Rust appelle ppk::decode_bounded sur un journal forgé (20 000 époques à 500 Hz, un
    # satellite). Ici : le même refus vu par la route du service PPK (rover_ppk::run_job), avec
    # un journal à 500 Hz de mh-gnss (501 époques, ciel complet).
    h, rv = hub_ppk(e)
    journal = journal_rover(e, 'forge-500hz', 1, 0.002)
    e.v('#1', len(journal) < 1024 * 1024, 'journal forgé de moins de 1 Mio', len(journal))
    r, etat = calcul_ppk(e, h, rv, journal, 1)
    refus = (etat.g('error') or '') if etat else ''
    e.v('#2', r.statut == 202 and etat is not None and etat.g('state') == 'failed',
        'journal à 500 Hz déposé (202) : calcul refusé', (r.statut, etat.j if etat else None))
    e.v('#3', 'cadence' in refus, 'raison du refus : la cadence', refus)
    if getattr(e.pil.args, 'c_seul', False):
        nombre, duree = mesurer_journal('brut')
        e.v('#4', nombre >= 19999, 'lecture brute des 20 000 époques à un satellite', nombre)
        e.v('#5', 0 <= duree < 60, 'moins de 60 s entre première et dernière époque', duree)


@essai('audit_exterieur', 'f06_journal_ordinaire_accepte_et_trop_long_refuse')
def f06_ordinaire(e):
    # Journaux ordinaires : acceptés par les bornes (le calcul va jusqu'à chercher l'archive de la
    # base, absente ici) ; 7 h à une époque par 30 s : refusé (plus de 6 h).
    h, rv = hub_ppk(e)
    for k, nom, secondes, pas in (('#1', '1hz-10min', 599, 1), ('#3', '20hz-30s', 29.95, 0.05)):
        r, etat = calcul_ppk(e, h, rv, journal_rover(e, nom, secondes, pas), 2 if k == '#1' else 3)
        refus = (etat.g('error') or '') if etat else ''
        e.v(k, r.statut == 202 and 'aucune donnée archivée de la base' in refus,
            'journal ordinaire (1 Hz pendant 10 min, 20 Hz pendant 30 s) : passe les bornes, le calcul '
            'atteint la recherche de l\'archive de la base', (r.statut, refus))
        if getattr(e.pil.args, 'c_seul', False):
            n, _ = mesurer_journal('1hz' if k == '#1' else '20hz')
            e.v('#2' if k == '#1' else '#4', n >= 599, 'au moins 599 époques sur 600', n)
    r, etat = calcul_ppk(e, h, rv, journal_rover(e, '7h-30s', 7 * 3600, 30), 4)
    refus = (etat.g('error') or '') if etat else ''
    e.v('#5', r.statut == 202 and etat is not None and etat.g('state') == 'failed',
        'journal de 7 h déposé (202) : calcul refusé', (r.statut, etat.j if etat else None))
    e.v('#6', '6 h' in refus, 'raison du refus : plus de 6 h', refus)


@essai('audit_exterieur', 'f11_jeton_de_session_accepte_dans_l_adresse')
def f11(e):
    h = hub_audit(e, False)
    jeton = e.jeton_admin(sub=424242, nom='fantome', heures=12)
    r = e.http(h, 'GET', f'/api/v1/me?token={jeton}', nom='GET /api/v1/me?token=<jeton>')
    e.v('#1', r.statut == 200, 'jeton de session dans l\'adresse (?token=) : accepté (état actuel, F-11 non corrigée)', r.statut)
    e.v('#2', r.g('role') == 'admin', 'rôle lu dans le jeton : administrateur', r.j)
    r = e.http(h, 'GET', '/api/v1/me')
    e.v('#3', r.statut == 401, 'sans jeton : 401', r.statut)


# ----------------------------------------------------------------------------- securite_comptes.rs
#
# `banc(smtp)` de l'essai : base neuve migrée (sans premier démarrage), HUB_TRUSTED_PROXIES=127.0.0.1
# (le client annonce son adresse par X-Forwarded-For), SMTP injoignable si `smtp`. Ici : copie de la
# base modèle (premier démarrage fait : le compte « admin » existe déjà), mêmes variables. Les
# comptes de l'essai sont créés par `hubctl user add` de chaque côté (l'essai Rust les insère avec
# auth::hash_password) ; `securite::reset_password_local` est appelée par `hubctl user passwd`.

class Comptes:
    def __init__(self, e, smtp, nom='hub'):
        env = {'HUB_TRUSTED_PROXIES': '127.0.0.1'}
        if smtp:
            env.update(SMTP_URL='smtp://127.0.0.1:1', SMTP_FROM='hub@exemple.invalid')
        self.e = e
        self.h = e.hub(nom, env=env)

    def user(self, nom, mdp, role, email=None):
        if nom == 'admin':
            # Le compte du premier démarrage existe : on lui donne le mot de passe de l'essai.
            code, _, err = self.e.hubctl(self.h, 'user', 'passwd', nom, mdp)
            self.e.sql(self.h, "DELETE FROM alerts WHERE key LIKE 'securite:reinitialisation-locale:%'")
        else:
            code, _, err = self.e.hubctl(self.h, 'user', 'add', nom, role, mdp)
        if code != 0:
            raise RuntimeError(f'création du compte {nom} : {err}')
        if email:
            self.e.sql(self.h, f"UPDATE users SET email = '{email}' WHERE username = '{nom}'")
        return self.e.scalaire(self.h, f"SELECT id FROM users WHERE username = '{nom}'")

    def post(self, chemin, ip, jeton, corps, **kw):
        return self.e.http(self.h, 'POST', f'/api/v1{chemin}', jeton=jeton, json=corps,
                           entetes={'X-Forwarded-For': ip}, **kw)

    def me(self, jeton):
        return self.e.http(self.h, 'GET', '/api/v1/me', jeton=jeton).statut

    def login(self, user, mdp, ip, **kw):
        return self.post('/auth/login', ip, None, {'username': user, 'password': mdp}, **kw)

    def token(self, user, mdp, ip):
        r = self.login(user, mdp, ip)
        self.e.v('token#1', r.statut == 200, 'connexion (jeton des scripts) : 200', (r.statut, r.j))
        return r.g('token')

    def alert(self, comme, comme_c=None):
        """Message de la dernière alerte dont la clé ressemble à `comme`. `comme_c` : la clé du
        hub C quand elle diffère de celle du Rust (écart voulu D4 : numéro du compte, adresse
        abrégée). Le message relevé pour la comparaison est celui du Rust réécrit selon D4."""
        cle = comme if self.e.rust() or comme_c is None else comme_c
        m = self.e.sql(self.h, f"SELECT message FROM alerts WHERE key LIKE '{cle}' ORDER BY id DESC LIMIT 1")
        self.e.note(f'alerte « {comme} »', cadre.masquer_valeurs(self.e.d4(self.h, m)))
        return m or None

    def cite(self, m, adresse):
        """L'alerte cite l'adresse : entière pour le Rust ; pour le C, abrégée (« a.b.c.x ») et
        jamais entière (écart voulu D4)."""
        if self.e.rust():
            return adresse in (m or '')
        return adresse.rsplit('.', 1)[0] + '.x' in (m or '') and adresse not in (m or '')

    def cookie(self, user, mdp, ip):
        r = self.e.http(self.h, 'POST', '/api/v1/auth/login', json={'username': user, 'password': mdp},
                        entetes={'X-Forwarded-For': ip, 'User-Agent': f'Essai {ip}'})
        self.e.v('cookie#1', r.statut == 200, 'connexion d\'un navigateur : 200', r.statut)
        pose = next((x for x in r.hs('set-cookie') if x.startswith('rtkc_hub_session=')), None)
        self.e.v('cookie#2', pose is not None, 'cookie de session posé (rtkc_hub_session)', r.entetes)
        return (pose or '').split(';')[0], pose or ''

    def with_cookie(self, methode, chemin, cookie, corps=None, **kw):
        r = self.e.http(self.h, methode, f'/api/v1{chemin}', json=corps,
                        entetes={'Cookie': cookie, 'Origin': f'http://127.0.0.1:{self.h.port}'}, **kw)
        pose = next((x.split(';')[0] for x in r.hs('set-cookie') if x.startswith('rtkc_hub_session=')), None)
        return r, pose

    def me_cookie(self, cookie):
        return self.with_cookie('GET', '/me', cookie)[0].statut

    def reset_local(self, nom, mdp):
        code, _, err = self.e.hubctl(self.h, 'user', 'passwd', nom, mdp)
        self.e.note(f'hubctl user passwd {nom} : code de sortie', code)
        return code == 0


@essai('securite_comptes', 'verrouillage_progressif_par_compte_et_par_adresse')
def verrouillage(e):
    b = Comptes(e, False)
    b.user('alice', 'mot-de-passe-alice', 'operator')
    for i in range(5):
        e.v('#1', b.login('alice', 'faux', f'198.51.100.{i}').statut == 401, 'cinq échecs permis : 401')
    e.v('#2', b.login('alice', 'faux', '198.51.100.9').statut == 401, 'sixième échec : compté (401), puis le verrou commence')
    r = b.login('alice', 'mot-de-passe-alice', '198.51.100.10', masques=('retry_after_s', 'retry-after'))
    e.v('#3', (r.statut, r.g('code')) == (429, 'quota_exceeded'),
        'compte verrouillé : 429 quota_exceeded, même avec le bon mot de passe et d\'une autre adresse', (r.statut, r.j))
    e.v('#4', isinstance(r.g('retry_after_s'), int) and r.g('retry_after_s') >= 1, 'retry_after_s d\'au moins 1 s', r.j)
    alice = b.e.sql(b.h, "SELECT id FROM users WHERE username = 'alice'")
    m = b.alert('securite:connexion:compte:alice', f'securite:connexion:compte:{alice}')
    # Hub C (écart voulu D4) : l'alerte donne le numéro du compte, jamais son nom.
    e.v('#5', m is not None and (e.rust() or ('alice' not in m and f'compte n° {alice}' in m)),
        'alerte de rafale levée pour le compte', m)
    e.v('#6', 'Que faire' in (m or ''), 'l\'alerte dit quoi faire', m)
    for i in range(6):
        e.v('#7', b.login(f'inconnu{i}', 'x', '203.0.113.77').statut == 401, 'six comptes différents de la même adresse : 401')
    b.user('bob', 'mot-de-passe-de-bob', 'viewer')
    r = b.login('bob', 'mot-de-passe-de-bob', '203.0.113.77', masques=('retry_after_s', 'retry-after'))
    e.v('#8', r.statut == 429, 'adresse verrouillée : 429 même avec un bon mot de passe', r.statut)
    e.v('#9', b.login('bob', 'mot-de-passe-de-bob', '203.0.113.78').statut == 200, 'une autre adresse n\'est pas touchée : 200')


@essai('securite_comptes', 'changer_son_mot_de_passe_deconnecte_les_autres_sessions')
def changer_mdp(e):
    b = Comptes(e, False)
    b.user('carole', 'ancien-mot-de-passe', 'operator')
    a = b.token('carole', 'ancien-mot-de-passe', '192.0.2.1')
    autre = b.token('carole', 'ancien-mot-de-passe', '192.0.2.2')
    e.v('#1', (b.me(a), b.me(autre)) == (200, 200), 'deux sessions du même compte : valables')
    r = b.post('/me/password', '192.0.2.1', a, {'current': 'faux', 'new': 'nouveau-mot-de-passe'})
    e.v('#2', r.statut == 400, 'changement sans le bon ancien mot de passe : 400', (r.statut, r.j))
    r = b.post('/me/password', '192.0.2.1', a, {'current': 'ancien-mot-de-passe', 'new': 'nouveau-mot-de-passe'})
    e.v('#3', r.statut == 200, 'changement avec l\'ancien et le nouveau : 200', (r.statut, r.j))
    neuf = r.g('token')
    e.v('#4', b.me(autre) == 401, 'autre appareil déconnecté : 401')
    e.v('#5', b.me(a) == 401, 'ancien jeton de cet appareil refusé aussi : 401')
    e.v('#6', b.me(neuf) == 200, 'nouveau jeton rendu par le changement : valable')
    e.v('#7', b.login('carole', 'ancien-mot-de-passe', '192.0.2.3').statut == 401, 'ancien mot de passe : 401')
    e.v('#8', b.login('carole', 'nouveau-mot-de-passe', '192.0.2.3').statut == 200, 'nouveau mot de passe : 200')
    e.sql(b.h, "UPDATE users SET disabled = true WHERE username = 'carole'")
    e.v('#9', b.me(neuf) == 401, 'compte désactivé : session refusée aussitôt (401)')


@essai('securite_comptes', 'reinitialisation_locale')
def reinit_locale(e):
    b = Comptes(e, False)
    ident = b.user('admin', 'mot-de-passe-oublie', 'admin')
    t = b.token('admin', 'mot-de-passe-oublie', '192.0.2.10')
    e.sql(b.h, f"INSERT INTO password_resets (user_id, token_hash, expires_at) VALUES ({ident}, 'x', now() + interval '10 minutes')")
    e.v('#1', not b.reset_local('admin', 'court'), 'réinitialisation locale avec un mot de passe trop court : refusée')
    e.v('#2', not b.reset_local('personne', 'assez-long-pour-passer'), 'réinitialisation locale d\'un compte inconnu : refusée')
    if not b.reset_local('admin', 'choisi-sur-la-machine'):
        raise RuntimeError('réinitialisation locale refusée')
    e.v('#3', b.me(t) == 401, 'session ouverte révoquée : 401')
    e.v('#4', b.login('admin', 'mot-de-passe-oublie', '192.0.2.11').statut == 401, 'ancien mot de passe : 401')
    e.v('#5', b.login('admin', 'choisi-sur-la-machine', '192.0.2.11').statut == 200, 'mot de passe choisi sur la machine : 200')
    e.v('#6', e.scalaire(b.h, 'SELECT count(*) FROM password_resets WHERE used_at IS NULL') == 0,
        'liens de courriel encore ouverts annulés')
    e.v('#7', b.alert('securite:reinitialisation-locale:%') is not None, 'action journalisée par une alerte')


@essai('securite_comptes', 'lien_a_usage_unique_expire_rejoue')
def lien_unique(e):
    import hashlib
    b = Comptes(e, True)
    ident = b.user('denis', 'mot-de-passe-denis', 'operator', 'denis@exemple.invalid')
    t = b.token('denis', 'mot-de-passe-denis', '192.0.2.20')
    for jeton, quand in (('jeton-valable-0123456789', '10 minutes'), ('jeton-expire-0123456789', '-1 minutes')):
        # password::token_hash : SHA-256 du jeton, en hexadécimal.
        e.sql(b.h, f"INSERT INTO password_resets (user_id, token_hash, expires_at) VALUES ({ident}, "
                   f"'{hashlib.sha256(jeton.encode()).hexdigest()}', now() + interval '{quand}')")
    reset = lambda jeton, mdp: b.post('/auth/reset', '192.0.2.21', None, {'token': jeton, 'password': mdp})
    r = reset('jeton-expire-0123456789', 'nouveau-mot-de-passe')
    e.v('#1', r.statut == 400, 'lien expiré : 400', (r.statut, r.j))
    r = reset('jeton-invente-0000000000', 'nouveau-mot-de-passe')
    e.v('#2', r.statut == 400, 'lien inconnu : 400', (r.statut, r.j))
    r = reset('jeton-valable-0123456789', 'nouveau-mot-de-passe')
    e.v('#3', r.statut == 200, 'lien valable : 200', (r.statut, r.j))
    r = reset('jeton-valable-0123456789', 'encore-un-autre-mdp')
    e.v('#4', r.statut == 400, 'lien rejoué : 400', (r.statut, r.j))
    e.v('#5', b.me(t) == 401, 'sessions du compte révoquées : 401')
    e.v('#6', b.login('denis', 'nouveau-mot-de-passe', '192.0.2.22').statut == 200, 'connexion avec le nouveau mot de passe : 200')
    e.v('#7', b.alert('securite:reinitialisation:%') is not None, 'alerte de réinitialisation levée')


@essai('securite_comptes', 'oubli_reponse_identique_et_quota')
def oubli(e):
    b = Comptes(e, True)
    ident = b.user('emma', 'mot-de-passe-emma', 'viewer', 'emma@exemple.invalid')
    connu = b.post('/auth/forgot', '192.0.2.30', None, {'login': 'emma'})
    inconnu = b.post('/auth/forgot', '192.0.2.31', None, {'login': 'personne@exemple.invalid'})
    e.v('#1', (connu.statut, inconnu.statut) == (200, 200), 'mot de passe oublié, compte connu ou non : 200')
    e.v('#2', connu.j == inconnu.j, 'réponse identique pour un compte connu ou inconnu', (connu.j, inconnu.j))
    lignes = [l.split('|') for l in e.sql(b.h, "SELECT user_id, token_hash, expires_at BETWEEN now() + interval "
              "'29 minutes' AND now() + interval '31 minutes' FROM password_resets").split('\n') if l]
    e.v('#3', len(lignes) == 1, 'un seul lien créé (compte connu qui a une adresse)', lignes)
    e.v('#4', bool(lignes) and int(lignes[0][0]) == ident, 'lien du bon compte')
    e.v('#5', bool(lignes) and len(lignes[0][1]) == 64, 'empreinte SHA-256 en base, jamais le jeton')
    e.v('#6', bool(lignes) and lignes[0][2] == 't', 'lien valable 30 minutes')
    codes = [b.post('/auth/forgot', '192.0.2.40', None, {'login': f'x{i}'}, masques=('retry_after_s', 'retry-after')).statut
             for i in range(8)]
    e.v('#7', 429 in codes, 'quota par adresse : 429 après quelques demandes', codes)
    for i in range(8):
        r = b.post('/auth/forgot', f'198.18.0.{i}', None, {'login': 'EMMA'})
        e.v('#8', (r.statut, r.j) == (200, connu.j), 'quota par compte : même réponse (200), silencieux', (r.statut, r.j))
    n = e.scalaire(b.h, f'SELECT count(*) FROM password_resets WHERE user_id = {ident}')
    e.note('liens créés pour le compte', n)
    e.v('#9', n <= 5, 'au plus cinq liens pour un seul compte', n)
    r = e.http(b.h, 'GET', '/api/v1/auth/forgot')
    e.v('#10', r.g('email') is True, 'avec SMTP : la page propose le courriel')
    sans = Comptes(e, False, 'sans-smtp')
    r = e.http(sans.h, 'GET', '/api/v1/auth/forgot')
    e.v('#11', r.g('email') is False, 'sans SMTP : pas de courriel proposé')
    e.v('#12', 'reset-password' in (r.g('local') or ''), 'sans SMTP : la voie locale (reset-password) est indiquée', r.j)


@essai('securite_comptes', 'alertes_adresse_nouvelle_et_identifiant_piege')
def alertes(e):
    b = Comptes(e, False)
    b.user('chef', 'mot-de-passe-du-chef', 'admin')
    b.token('chef', 'mot-de-passe-du-chef', '192.168.1.10')
    e.v('#1', b.alert('securite:admin-nouvelle-adresse:%') is None, 'première connexion d\'un administrateur : pas d\'alerte')
    b.token('chef', 'mot-de-passe-du-chef', '192.168.1.10')
    e.v('#2', b.alert('securite:admin-nouvelle-adresse:%') is None, 'même adresse : pas d\'alerte')
    b.token('chef', 'mot-de-passe-du-chef', '192.168.1.66')
    m = b.alert('securite:admin-nouvelle-adresse:%')
    e.v('#3', m is not None, 'administrateur depuis une adresse jamais vue : alerte')
    e.v('#4', b.cite(m, '192.168.1.66') and 'Que faire' in (m or ''), 'l\'alerte cite l\'adresse et dit quoi faire', m)
    e.v('#5', b.login('root', '123456', '192.168.1.99').statut == 401, 'identifiant piège « root » : 401')
    m = b.alert('securite:leurre:%')
    e.v('#6', m is not None, 'identifiant piège essayé : alerte du leurre')
    e.v('#7', 'root' in (m or '') and b.cite(m, '192.168.1.99'), 'l\'alerte cite l\'identifiant et l\'adresse', m)


@essai('securite_comptes', 'session_du_navigateur_jusqu_a_se_deconnecter')
def session_navigateur(e):
    b = Comptes(e, False)
    b.user('fanny', 'mot-de-passe-fanny', 'admin')
    c, pose = b.cookie('fanny', 'mot-de-passe-fanny', '192.0.2.50')
    e.v('#1', 'HttpOnly' in pose and 'SameSite=Strict' in pose, 'cookie HttpOnly et SameSite=Strict', pose)
    e.v('#2', 'Max-Age=31536000' in pose, 'cookie d\'un an (Max-Age=31536000)', pose)
    e.v('#3', b.me_cookie(c) == 200, 'session du navigateur valable : 200')
    e.sql(b.h, "UPDATE user_sessions SET created_at = now() - interval '21 days', last_seen = now() - interval '21 days'")
    e.v('#4', b.me_cookie(c) == 200, 'trois semaines sans venir : toujours valable (pas d\'expiration à 12 h)')
    e.v('#5', e.sql(b.h, "SELECT bool_and(last_seen > now() - interval '1 minute') FROM user_sessions") == 't',
        'renouvellement glissant : activité remise à maintenant')
    e.sql(b.h, "UPDATE user_sessions SET last_seen = now() - interval '366 days'")
    e.v('#6', b.me_cookie(c) == 401, 'un an et un jour sans activité : 401')
    c2, _ = b.cookie('fanny', 'mot-de-passe-fanny', '192.0.2.51')
    r, pose = b.with_cookie('POST', '/auth/logout', c2)
    e.v('#7', r.statut == 200, '« Se déconnecter » : 200', r.statut)
    e.v('#8', pose == 'rtkc_hub_session=', 'cookie effacé par la déconnexion', pose)
    e.v('#9', b.me_cookie(c2) == 401, 'session révoquée côté hub, même si le navigateur la garde : 401')
    c3, _ = b.cookie('fanny', 'mot-de-passe-fanny', '192.0.2.52')
    r = e.http(b.h, 'POST', '/api/v1/me/sessions/revoke-all', entetes={'Cookie': c3, 'Origin': 'https://site.example'})
    e.v('#10', r.statut == 403, 'écriture par la page d\'un autre site avec le cookie : 403', r.statut)
    e.v('#11', b.me_cookie(c3) == 200, 'la session n\'a pas été touchée : 200')


@essai('securite_comptes', 'sessions_listees_fermees_et_revoquees')
def sessions_listees(e):
    b = Comptes(e, False)
    b.user('gael', 'mot-de-passe-gael', 'admin')
    pc, _ = b.cookie('gael', 'mot-de-passe-gael', '192.0.2.60')
    tel, _ = b.cookie('gael', 'mot-de-passe-gael', '192.0.2.61')
    r, _ = b.with_cookie('GET', '/me/sessions', pc)
    e.v('#1', r.statut == 200, 'liste de mes sessions : 200', (r.statut, r.j))
    liste = r.g('sessions') or []
    e.v('#2', len(liste) == 2, 'deux sessions listées', liste)
    ligne_tel = next((x for x in liste if x.get('ip') == '192.0.2.61'), {})
    e.v('#3', ligne_tel.get('current') is False, 'la session du téléphone n\'est pas la session courante', ligne_tel)
    e.v('#4', ligne_tel.get('user_agent') == 'Essai 192.0.2.61', 'appareil (User-Agent) de la session', ligne_tel)
    e.v('#5', any(x.get('current') is True and x.get('ip') == '192.0.2.60' for x in liste), 'session courante : celle du PC, avec son adresse', liste)
    r, _ = b.with_cookie('DELETE', f'/me/sessions/{ligne_tel.get("id")}', pc, nom='DELETE /api/v1/me/sessions/<id>')
    e.v('#6', r.statut == 200, 'fermeture de la session du téléphone depuis le PC : 200', r.statut)
    e.v('#7', b.me_cookie(tel) == 401, 'session fermée : 401')
    e.v('#8', b.me_cookie(pc) == 200, 'session du PC intacte : 200')
    autre, _ = b.cookie('gael', 'mot-de-passe-gael', '192.0.2.62')
    r, nouveau = b.with_cookie('POST', '/me/password', pc, {'current': 'mot-de-passe-gael', 'new': 'nouveau-mot-de-passe-gael'})
    e.v('#9', r.statut == 200, 'changement du mot de passe depuis le navigateur : 200', (r.statut, r.j))
    e.v('#10', nouveau is not None, 'nouvelle session posée pour ce navigateur')
    e.v('#11', b.me_cookie(autre) == 401, 'autre navigateur déconnecté : 401')
    e.v('#12', b.me_cookie(pc) == 401, 'ancienne session de ce navigateur révoquée aussi : 401')
    e.v('#13', b.me_cookie(nouveau or '') == 200, 'nouvelle session valable : 200')
    jeton = b.token('gael', 'nouveau-mot-de-passe-gael', '192.0.2.63')
    deux, _ = b.cookie('gael', 'nouveau-mot-de-passe-gael', '192.0.2.64')
    r, efface = b.with_cookie('POST', '/me/sessions/revoke-all', nouveau or '')
    e.v('#14', r.statut == 200, '« Déconnecter tous les appareils » : 200', (r.statut, r.j))
    e.v('#15', efface == 'rtkc_hub_session=', 'cookie effacé', efface)
    for c in (nouveau or '', deux):
        e.v('#16', b.me_cookie(c) == 401, 'toutes les sessions du navigateur révoquées : 401')
    e.v('#17', b.me(jeton) == 401, 'jeton des scripts révoqué aussi : 401')
    c, _ = b.cookie('gael', 'nouveau-mot-de-passe-gael', '192.0.2.65')
    if not b.reset_local('gael', 'remis-sur-la-machine'):
        raise RuntimeError('réinitialisation locale refusée')
    e.v('#18', b.me_cookie(c) == 401, 'réinitialisation sur la machine : session du navigateur révoquée (401)')
    c, _ = b.cookie('gael', 'remis-sur-la-machine', '192.0.2.66')
    e.sql(b.h, "UPDATE users SET disabled = true WHERE username = 'gael'")
    e.v('#19', b.me_cookie(c) == 401, 'compte désactivé : session refusée aussitôt (401)')


# ----------------------------------------------------------------------------- liaison_station.rs
#
# `config(tls_dir, updates_dir, tls_admin)` de l'essai : connexion par compte, MFA facultative,
# HTTPS des stations pour 127.0.0.1, HTTP des stations depuis la boucle locale seulement, mises à
# jour par le tunnel ; `state()` : tunnel WireGuard 10.88.0. Ici, les mêmes réglages par les
# variables d'environnement du vrai programme, qui crée lui-même son AC et son certificat.

def hub_liaison(e, nom='hub', *, tls_admin='open', auth_off=False, tls='127.0.0.1', env=None, **kw):
    v = {'HUB_AUTH': 'off' if auth_off else 'on', 'HUB_MFA': 'optional', 'HUB_TLS_ADMIN': tls_admin,
         'HUB_TLS_SANS': '127.0.0.1', 'HUB_STATION_HTTP': 'loopback',
         'WG_ENABLE': '1'}
    v.update(env or {})
    return e.hub(nom, env=v, tls=tls, **kw)


# ---- 4. HUB_TLS_ADMIN=vpn : par l'HTTPS des stations, les comptes ne passent que par le tunnel
#
# L'essai Rust simule l'adresse du pair par un en-tête d'essai. Ici le client se présente
# réellement depuis cette adresse. Un écouteur n'est qu'IPv4 ou IPv6 : deux hubs, l'un écoute en
# IPv4 (pairs IPv4), l'autre sur « [::] » (pairs IPv6 ; un client IPv4 y est vu « ::ffff:a.b.c.d »).

def statut_de(e, h, methode, chemin, pair, jeton=None, tls=True):
    """`status_of` de l'essai : toute requête POST porte le corps d'une connexion."""
    source, hote = pair, None
    if pair.startswith('::ffff:'):
        source, hote = pair[7:], '127.0.0.1'   # client IPv4 vers l'écouteur « [::] »
    return e.http(h, methode, f'/api/v1{chemin}', tls=tls, pair=source, hote=hote, jeton=jeton,
                  json={'username': 'admin', 'password': 'faux'} if methode == 'POST' else None,
                  masques=('listen',),   # adresse d'écoute rendue par /station-ca : son port est tiré
                  nom=f'{methode} /api/v1{chemin}{" (HTTPS)" if tls else ""} depuis {pair}')


@essai('liaison_station', 'administration_par_8443_reservee_au_tunnel')
def admin_8443(e):
    admin = e.jeton_admin()
    v4 = hub_liaison(e, 'vpn-ipv4', tls_admin='vpn', sans_base=True)
    # (certificat émis aussi pour ::1 : le client du pilote vérifie l'adresse qu'il joint)
    v6 = hub_liaison(e, 'vpn-ipv6', tls_admin='vpn', tls='[::]', sans_base=True,
                     env={'HUB_TLS_SANS': '127.0.0.1,::1'}) if e.pil.ipv6 else None
    hub_de = lambda pair: v6 if ':' in pair else v4
    hors, tunnel = ['203.0.113.7', '192.168.1.64', '10.88.1.5', '2001:db8::7'], \
        ['10.88.0.5', '10.88.0.254', '::ffff:10.88.0.9', '127.0.0.1', '::1']
    if not v6:
        hors, tunnel = [p for p in hors if ':' not in p], [p for p in tunnel if ':' not in p]
    for pair in hors:
        for m, chemin, jeton in (('POST', '/auth/login', None), ('GET', '/auth/totp', admin),
                                 ('GET', '/station-ca', admin), ('GET', '/pairing', admin),
                                 ('GET', '/bases', admin), ('GET', '/vpn', admin)):
            r = statut_de(e, hub_de(pair), m, chemin, pair, jeton)
            e.v('#1', (r.statut, r.g('code')) == (403, 'forbidden'),
                'hors tunnel (internet, réseau local, autre sous-réseau, IPv6) par 8443 : 403 forbidden sur la '
                'connexion et les routes des comptes', f'{pair} {chemin} : {r.statut} {r.j}')
    for pair in tunnel:
        r = statut_de(e, hub_de(pair), 'GET', '/station-ca', pair, admin)
        e.v('#2', r.statut == 200, 'par le tunnel (IPv4 ou IPv4 projetée) et la boucle locale : l\'administration répond (200)',
            f'{pair} : {r.statut} {r.j}')
        r = statut_de(e, hub_de(pair), 'POST', '/auth/login', pair)
        e.v('#3', r.statut not in (0, 403), 'par le tunnel : la connexion n\'est pas refusée par la garde',
            f'{pair} : {r.statut}')
    r = statut_de(e, v4, 'GET', '/station-ca', '10.88.0.5')
    e.v('#4', r.statut == 401, 'sans jeton, même par le tunnel : 401', r.statut)
    r = statut_de(e, v4, 'POST', '/pairing', '203.0.113.7')
    e.v('#5', r.statut not in (0, 403), 'appairage ouvert aux stations de partout : pas de 403', (r.statut, r.j))
    r = statut_de(e, v4, 'GET', '/station/status', '203.0.113.7')
    e.v('#6', (r.statut, r.g('code')) == (401, 'token_missing'), 'API des stations de partout : 401 token_missing', (r.statut, r.j))
    if v6:
        # En plus de l'essai Rust : pairs IPv4 vus par l'écouteur « [::] », dont la boucle locale
        # IPv4 (« ::ffff:127.0.0.1 »). Pas de valeur attendue ici : Rust et C doivent répondre pareil.
        for pair in ('::ffff:127.0.0.1', '::ffff:203.0.113.7', '::ffff:192.168.1.64', '::ffff:10.88.1.5'):
            statut_de(e, v6, 'GET', '/station-ca', pair, admin)
            statut_de(e, v6, 'POST', '/auth/login', pair)
    ouvert = hub_liaison(e, 'ouvert', tls_admin='open', sans_base=True)
    r = statut_de(e, ouvert, 'GET', '/station-ca', '203.0.113.7', admin)
    e.v('#7', r.statut == 200, 'HUB_TLS_ADMIN=open (défaut) : pas de garde (200)', r.statut)
    r = statut_de(e, v4, 'GET', '/station-ca', '192.168.1.20', admin, tls=False)
    e.v('#8', r.statut == 200, 'écouteur HTTP (8080) non concerné par la garde : 200', r.statut)
    r = statut_de(e, v4, 'POST', '/pairing', '192.168.1.64', tls=False)
    e.v('#9', (r.statut, r.g('error')) == (403, 'tls_required'), 'appairage par HTTP : 403 tls_required', (r.statut, r.j))


@essai('liaison_station', 'garde_du_tunnel_meme_en_mode_developpement')
def garde_dev(e):
    h = hub_liaison(e, tls_admin='vpn', auth_off=True, sans_base=True)
    r = statut_de(e, h, 'GET', '/station-ca', '192.168.1.64')
    e.v('#1', r.statut == 403, 'HUB_AUTH=off : réseau local par 8443, hors tunnel : 403', (r.statut, r.j))
    r = statut_de(e, h, 'GET', '/station-ca', '10.88.0.5')
    e.v('#2', r.statut == 401, 'HUB_AUTH=off : tunnel sans compte : 401 (jamais administrateur, F-01)', (r.statut, r.j))
    r = statut_de(e, h, 'GET', '/station-ca', '127.0.0.1')
    e.v('#3', r.statut == 200, 'HUB_AUTH=off : boucle locale : 200', (r.statut, r.j))


# ---- 1. AC du hub épinglée par la Station : la part du hub, en HTTPS réel
#
# Les deux essais Rust mettent le client de la Station face à un hub scripté qui sert le
# certificat produit par `tls::ensure`. Ici c'est le vrai hub qui crée son AC et sert son
# certificat ; le pilote fait ce que fait la Station (AC épinglée, adresse vérifiée). Ce que dit et
# affiche la Station elle-même se rejoue à l'étape 3.

@essai('liaison_station', 'la_station_refuse_un_certificat_etranger_a_l_ac_enregistree')
def ac_etrangere(e):
    a, b = hub_liaison(e, 'hub-a'), hub_liaison(e, 'hub-b')
    e.v('#1', cadre.empreinte_ac(a.ca.read_text()) != cadre.empreinte_ac(b.ca.read_text()),
        'deux hubs, deux AC différentes (chaque hub crée la sienne)')
    r = e.http(a, 'GET', '/api/v1/meta', tls=True, ca=a.ca, nom='GET /api/v1/meta (HTTPS, AC du hub A épinglée)')
    e.v('#2', r.statut == 200, 'AC du hub A épinglée, c\'est A qui répond : lecture acceptée (200)', (r.statut, r.erreur))
    e.v('#3', isinstance(r.g('hub_instance_id'), str), 'le document meta porte l\'identité du hub (hub_instance_id)', r.j)
    r = e.http(b, 'GET', '/api/v1/station/status', tls=True, ca=a.ca, jeton='st1.essai0000001.0123456789abcdefghijklmnopqrstuv',
               nom='GET /api/v1/station/status sur le hub B (HTTPS, AC du hub A épinglée)')
    e.v('#5', r.statut == 0 and (r.erreur or '').startswith('certificat refusé'),
        'certificat d\'une autre AC (hub B) : refus à la poignée de main, aucune réponse HTTP', (r.statut, r.erreur))
    e.v('#9', r.statut == 0, 'la requête, donc le jeton, n\'est jamais partie vers le certificat refusé', r.statut)
    e.v('#10', r.statut == 0, 'aucune requête HTTP n\'a abouti sur le hub B', r.statut)


@essai('liaison_station', 'la_station_refuse_un_certificat_sans_l_adresse_du_hub_et_accepte_son_renouvellement')
def certificat_renouvele(e):
    h = hub_liaison(e, env={'HUB_TLS_SANS': '10.88.0.1'})
    ac, feuille = h.ca.read_text(), None
    r = e.http(h, 'GET', '/api/v1/meta', tls=True, nom='GET /api/v1/meta (HTTPS, certificat émis pour 10.88.0.1 seulement)')
    e.v('#1', r.statut == 0 and (r.erreur or '').startswith('certificat refusé'),
        'certificat du bon hub émis pour l\'adresse du tunnel seulement : refusé à l\'adresse 127.0.0.1', (r.statut, r.erreur))
    e.v('#2', 'IP address mismatch' in (r.erreur or ''), 'raison du refus : l\'adresse utilisée n\'est pas dans le certificat', r.erreur)
    e.v('#3', r.statut == 0, 'aucune requête HTTP n\'a abouti', r.statut)
    feuille = e.http(h, 'GET', '/health', tls=True, ca=False, relever=False).cert
    h = e.relancer(h, {'HUB_TLS_SANS': '127.0.0.1,10.88.0.1'})
    r = e.http(h, 'GET', '/api/v1/meta', tls=True, nom='GET /api/v1/meta (HTTPS, certificat réémis pour 127.0.0.1 et 10.88.0.1)')
    journal = h.texte_journal()
    e.v('#4', r.cert is not None and r.cert != feuille, 'le hub relancé avec d\'autres adresses réémet son certificat serveur')
    e.v('#5', r.cert != feuille, 'certificat serveur différent du précédent')
    e.v('#6', h.ca.read_text() == ac, 'même AC qu\'avant le renouvellement')
    e.v('#7', r.statut == 200, 'certificat renouvelé par la même AC : accepté par le client qui n\'a épinglé que l\'AC (200)',
        (r.statut, r.erreur, journal[-200:]))


# ---- 5. Avec PostgreSQL : appairage complet

class Liaison:
    """`Banc` de l'essai : hub complet sur une base jetable où existe la base ESSAI54, HTTPS des
    stations et HTTP de l'administration (opérateur : jeton d'administrateur « essai »)."""

    def __init__(self, e, *, auto=False):
        self.e = e
        self.h = hub_liaison(e, sql=["INSERT INTO bases (mountpoint, origin) VALUES ('ESSAI54', 'local')"])
        if auto and e.hub_c():
            # Comme banc.py, scénario appairage. La validation automatique exige
            # le contrôle des comptes des rovers, dans le dossier du Hub jetable.
            (self.h.racine / 'caster' / 'caster.yaml').write_text('rover_auth_file: ./rover.auth\n')
        self.jwt = e.jeton_admin()

    def operator(self, methode, chemin, corps=None, **kw):
        return self.e.http(self.h, methode, f'/api/v1{chemin}', jeton=self.jwt, json=corps, **kw)

    def pending(self, nom):
        r = self.operator('GET', '/pairing', masques=('ip',))
        self.e.v('pending#1', r.statut == 200, 'liste des demandes d\'appairage vue par l\'opérateur : 200', (r.statut, r.j))
        for x in r.g('requests') or []:
            if x.get('name') == nom:
                return x
        raise RuntimeError(f'demande « {nom} » absente : {r.j}')

    def code_of(self, ident):
        return self.e.sql(self.h, f"SELECT code FROM pairing_requests WHERE id = '{ident}'")

    def scalar(self, q):
        return self.e.scalaire(self.h, q)

    def temoin_essai54(self, numero, avant=None):
        # xmin change à chaque réécriture, même si les valeurs finissent par redevenir identiques.
        etat = self.e.sql(self.h, """SELECT state, origin,
            (SELECT count(*) FROM station_cles WHERE mountpoint = 'ESSAI54'),
            (SELECT count(*) FROM station_tokens WHERE mountpoint = 'ESSAI54'), xmin
            FROM bases WHERE mountpoint = 'ESSAI54'""")
        intacte = etat.split('|')[:4] == ['active', 'local', '0', '0'] and (avant is None or etat == avant)
        if not self.e.v(numero, intacte, 'ESSAI54 active, locale, sans clé ni jeton et sans réécriture'):
            raise SystemExit('Arrêt du banc : vérifier la base témoin ESSAI54')
        return etat

    def station(self, jeton, methode, chemin, **kw):
        """Requête de la Station reliée (`LienHub`) : HTTPS, AC du hub épinglée, jeton st1."""
        t = {'Accept': 'application/json'}
        t.update(kw.pop('entetes', {}))
        return self.e.http(self.h, methode, chemin, tls=True, jeton=jeton, entetes=t, **kw)


def open_reveal(e, st, extra):
    r = st.ouvrir(extra)
    e.v('open_reveal#1', r.statut == 201, 'demande d\'appairage ouverte : 201', (r.statut, r.j))
    ident = r.g('id')
    v = st.signee(st.cle, 'POST', f'/api/v1/pairing/{ident}/reveal', st.corps_revelation())
    e.v('open_reveal#2', v.statut == 200, 'révélation signée : 200', (v.statut, v.j))
    return ident, v, r


def poll(e, st, ident):
    v = st.signee(st.cle, 'GET', f'/api/v1/pairing/{ident}')
    e.v('poll#1', v.statut == 200, 'suivi signé de la demande : 200', (v.statut, v.j))
    return v


def corps_telemetrie(sample, instant):
    """`station_core::hub::telemetry_body` d'une Station dont l'unique chaîne est arrêtée (comme
    dans l'essai), l'état de la machine étant fixé pour que les deux hubs reçoivent le même corps."""
    return {'api_version': '1.0', 'mountpoint': 'ESSAI54', 'sample_id': sample,
            'observed_at_utc': instant,
            'time_scale': 'UTC',
            'host': {'uptime_s': 86400, 'load_1': 0.25, 'mem_used_pct': 40.0, 'cpu_temp_c': None},
            'network': {'source_sessions': None, 'uplink_bytes': None, 'outputs': []},
            'receiver': {'last_byte_age_s': None, 'crc_errors': None, 'connections': None, 'active_input': None,
                         'active_kind': None, 'inputs': 1, 'switches': 0, 'switches_last_hour': 0,
                         'crosscheck': [], 'health': None},
            'services': {'rtkc_station': 'running', 'edition': 'station'}}


@essai('liaison_station', 'appairage_complet_puis_etat_de_la_station_vu_du_hub')
def appairage_complet(e):
    b = Liaison(e)
    # 1. La Station demande : le hub garde le même code, sans le montrer à l'opérateur.
    session = Session(e, b.h, 'Station du poste d’essai')
    vue = b.pending('Station du poste d’essai')
    ident = vue['id']
    e.v('#1', vue.get('state') == 'pending', 'la demande est en attente chez l\'opérateur', vue)
    e.v('#2', 'code' not in vue, 'le code n\'est pas montré à l\'opérateur', vue)
    e.v('#3', b.code_of(ident) == session.code, 'même code des deux côtés (hub en base, Station recalculé)')
    pub, sn, hn = e.sql(b.h, f"SELECT station_pub, station_nonce, hub_nonce FROM pairing_requests WHERE id = '{ident}'").split('|')
    e.v('#4', cadre.code_appairage(session.ca_pem, pub, sn, hn) == session.code, 'formule du contrat 20.2 sur les valeurs gardées par le hub')
    e.v('#5', session.poll()[0] == 'pending', 'rien n\'est émis avant l\'acceptation : en attente')
    e.v('#6', b.scalar('SELECT count(*) FROM station_tokens') == 0, 'aucun jeton de station émis')
    # 2. L'opérateur se trompe.
    r = b.operator('POST', f'/pairing/{ident}/accept', {'mountpoint': 'INCONNUE', 'code': session.code})
    e.v('#7', r.statut == 404, 'acceptation pour une base inconnue : 404', (r.statut, r.j))
    e.v('#8', b.scalar('SELECT count(*) FROM station_tokens') == 0, 'aucun jeton émis')
    r = b.operator('POST', f'/pairing/{ident}/accept', {'mountpoint': 'ESSAI54'})
    e.v('#9', r.statut == 400, 'acceptation sans le code lu sur la Station : 400', (r.statut, r.j))
    e.v('#10', b.scalar('SELECT count(*) FROM station_tokens') == 0, 'aucun jeton émis')
    r = b.operator('POST', f'/pairing/{ident}/accept', {'mountpoint': 'ESSAI54', 'code': '0000-0000'})
    e.v('#11', (r.statut, r.g('code')) == (409, 'conflict'), 'code saisi différent : 409 conflict', (r.statut, r.j))
    e.v('#12', b.scalar('SELECT count(*) FROM station_tokens') == 0, 'aucun jeton émis')
    e.v('#13', session.poll()[0] == 'pending', 'la demande reste en attente')
    # 3. Acceptation avec le bon code (minuscules, espaces autour).
    r = b.operator('POST', f'/pairing/{ident}/accept', {'mountpoint': 'ESSAI54', 'code': f' {session.code.lower()} '})
    e.v('#14', r.statut == 200, 'acceptation avec le bon code, saisi en minuscules entre espaces : 200', (r.statut, r.j))
    etat, liaison = session.poll()
    e.v('#15', liaison is not None, 'liaison remise à la Station')
    e.v('#16', etat == 'accepted', 'état « accepted »', etat)
    liaison = liaison or {}
    e.v('#17', liaison.get('mountpoint') == 'ESSAI54', 'liaison pour la base ESSAI54', liaison.get('mountpoint'))
    e.v('#18', liaison.get('ca_pem') == b.h.ca.read_text(), 'AC remise = AC du hub (fichier ca.pem de son dossier)')
    e.v('#19', (liaison.get('update_signing_key') or '').startswith('ed25519:'), 'clé de publication des mises à jour remise')
    session.confirm()
    # 4. Rejeux.
    etat, rejouee = session.poll()
    e.v('#20', etat == 'done', 'après confirmation : état « done »', etat)
    e.v('#21', rejouee is None, 'jeton jamais rendu après confirmation')
    try:
        session.confirm()
        ok = True
    except Abandon as x:
        ok = str(x)
    e.v('#22', ok is True, 'confirmation répétée admise', ok)
    r = b.operator('POST', f'/pairing/{ident}/accept', {'mountpoint': 'ESSAI54'})
    e.v('#23', r.statut == 409, 'seconde acceptation : 409', r.statut)
    e.v('#24', b.scalar('SELECT count(*) FROM station_tokens') == 1, 'un seul jeton de station émis')
    e.v('#25', b.scalar("SELECT count(*) FROM pairing_requests WHERE state = 'done' AND token IS NULL") == 1,
        'jeton en clair effacé du hub')
    # 5. La Station lit le hub en HTTPS épinglé, avec son jeton.
    jeton = liaison.get('token')
    gen = b.station(jeton, 'GET', '/api/v1/station/generations')
    e.v('#26', gen.g('mountpoint') == 'ESSAI54', 'lecture de /station/generations avec le jeton remis : base ESSAI54', (gen.statut, gen.j))
    generation = gen.g('source_generation')
    # 6. État de la Station vu du hub.
    r = b.operator('GET', '/bases/ESSAI54/station-tokens')
    e.v('#27', r.statut == 200, 'jetons de la base vus par l\'opérateur : 200', (r.statut, r.j))
    jetons = r.g('tokens') or []
    e.v('#28', len(jetons) == 1, 'un jeton listé', jetons)
    e.v('#29', bool(jetons) and isinstance(jetons[0].get('last_used_at'), str), 'dernier usage du jeton visible', jetons)
    e.v('#30', bool(jetons) and jetons[0].get('token_id', '?') in (jeton or ''), 'identifiant du jeton listé = celui du jeton remis')
    sample = '5a4b3c2d-0000-4000-8000-000000000054'
    import datetime
    m = datetime.datetime.now(datetime.timezone.utc)
    # Instant de l'échantillon tiré une fois : les deux hubs reçoivent le même corps.
    instant = e.pil.ports.setdefault('instant-telemetrie', m.strftime('%Y-%m-%dT%H:%M:%S.') + f'{m.microsecond // 1000:03d}Z')
    corps = corps_telemetrie(sample, instant)
    gel = getattr(e.pil, 'gel', {}).get('instant-telemetrie')
    if gel and gel != instant:
        # Rejeu d'une référence figée : l'échantillon du hub C est daté du moment (voir
        # verif_integration.VALEURS_DU_MOMENT) ; son instant et l'empreinte exacte du corps envoyé
        # (body_sha256 de station_idempotency) sont ramenés à ceux du gel avant la comparaison.
        def empreinte_corps(c):
            return hashlib.sha256(cadre.json_serde(c).encode()).hexdigest()
        e.equivalences[instant] = gel
        e.equivalences[empreinte_corps(corps)] = empreinte_corps(corps_telemetrie(sample, gel))
    tete = {'Idempotency-Key': sample, 'If-Match': f'"{generation}"'}
    r = b.station(jeton, 'POST', '/api/v1/station/telemetry', json=corps, entetes=tete)
    e.v('#31', 200 <= r.statut < 300, 'télémétrie de la Station acceptée par le hub', (r.statut, r.j))
    e.v('#32', r.g('accepted') is True, 'réponse « accepted »', r.j)
    r = b.operator('GET', '/bases/ESSAI54/receiver')
    e.v('#33', r.statut == 200, 'fiche du récepteur de la base : 200', (r.statut, r.j))
    e.v('#34', isinstance(r.g('telemetry_at'), str), 'télémétrie visible dans la fiche', r.j)
    r = b.station(jeton, 'POST', '/api/v1/station/telemetry', json=corps, entetes=tete, nom='télémétrie rejouée (même échantillon)')
    e.v('#35', 200 <= r.statut < 300, 'même échantillon rejoué : accepté', (r.statut, r.j))
    e.v('#36', b.scalar("SELECT count(*) FROM telemetry WHERE mountpoint = 'ESSAI54'") == 1, 'sans doublon en base')
    # 7. Jeton révoqué par l'opérateur.
    r = b.operator('DELETE', f'/station-tokens/{jetons[0]["token_id"] if jetons else "x"}', nom='DELETE /api/v1/station-tokens/<id>')
    e.v('#37', r.statut == 200, 'révocation du jeton par l\'opérateur : 200', r.statut)
    r = b.station(jeton, 'GET', '/api/v1/station/generations', nom='GET /api/v1/station/generations (jeton révoqué)')
    e.v('#38', (r.statut, r.g('code')) == (401, 'token_revoked'), 'la Station est refusée : 401 token_revoked', (r.statut, r.j))


@essai('liaison_station', 'appairage_refuse_ou_expire_rien_n_est_emis')
def appairage_refuse(e):
    b = Liaison(e)
    session = Session(e, b.h, 'Station refusée')
    ident = b.pending('Station refusée')['id']
    e.v('#1', b.operator('POST', f'/pairing/{ident}/refuse').statut == 200, 'refus de l\'opérateur : 200')
    etat, liaison = session.poll()
    e.v('#2', etat == 'refused', 'la Station lit « refused »', etat)
    e.v('#3', liaison is None, 'aucune liaison remise')
    e.v('#4', b.operator('POST', f'/pairing/{ident}/accept', {'mountpoint': 'ESSAI54'}).statut == 409,
        'une demande refusée ne s\'accepte plus : 409')
    session = Session(e, b.h, 'Station oubliée')
    ident = b.pending('Station oubliée')['id']
    e.sql(b.h, f"UPDATE pairing_requests SET expires_at = now() - interval '1 second' WHERE id = '{ident}'")
    e.v('#5', session.poll()[0] == 'expired', 'demande restée sans réponse : « expired »')
    e.v('#6', b.operator('POST', f'/pairing/{ident}/accept', {'mountpoint': 'ESSAI54'}).statut == 409,
        'une demande expirée ne s\'accepte plus : 409')
    session = Session(e, b.h, 'Station en retard')
    ident = b.pending('Station en retard')['id']
    r = b.operator('POST', f'/pairing/{ident}/accept', {'mountpoint': 'ESSAI54', 'code': b.code_of(ident)})
    e.v('#7', r.statut == 200, 'acceptation : 200', (r.statut, r.j))
    e.sql(b.h, f"UPDATE pairing_requests SET expires_at = now() - interval '1 second' WHERE id = '{ident}'")
    etat, liaison = session.poll()
    e.v('#8', etat == 'expired', 'liaison pas retirée à temps : « expired »', etat)
    e.v('#9', liaison is None, 'aucune liaison remise')
    try:
        session.confirm()
        refus = None
    except Abandon as x:
        refus = str(x)
    e.v('#10', refus is not None, 'confirmation d\'une demande expirée refusée', refus)
    e.v('#11', b.scalar('SELECT count(*) FROM pairing_requests WHERE token IS NOT NULL') == 0,
        'aucun jeton en clair ne reste sur le hub')


@essai('liaison_station', 'annulation_par_la_station_libere_la_place')
def annulation(e):
    b = Liaison(e)
    alerte = lambda ident: b.scalar(f"SELECT count(*) FROM alerts WHERE key = 'pairing:{ident}' AND resolved_at IS NULL")
    sessions = [Session(e, b.h, f'Station {n}') for n in range(3)]
    try:
        Session(e, b.h, 'Station de trop')
        refus = None
    except Abandon as x:
        refus = x
    e.v('#1', refus is not None, 'quatrième demande de la même adresse : refusée (borne de 3)')
    e.v('#2', refus is not None and refus.http == 429, 'refus en 429, que la Station reconnaît (HubBusy)', refus)
    for n, session in enumerate(sessions):
        ident = b.pending(f'Station {n}')['id']
        e.v('#3', alerte(ident) == 1, 'alerte ouverte pour la demande en attente')
        e.v('#4', session.cancel() == 'cancelled', 'annulation par la Station : « cancelled »')
        vue = b.pending(f'Station {n}')
        e.v('#5', (vue.get('state'), vue.get('decided_by')) == ('cancelled', 'station'),
            'chez l\'opérateur : annulée, décidée par la Station', vue)
        e.v('#6', alerte(ident) == 0, 'alerte levée')
        e.v('#7', session.cancel() == 'cancelled', 'annulation rejouée : sans effet et sans erreur')
        e.v('#8', session.poll()[0] == 'cancelled', 'suivi : « cancelled »')
        e.v('#9', b.operator('POST', f'/pairing/{ident}/accept', {'mountpoint': 'ESSAI54'}).statut == 409,
            'une demande annulée ne s\'accepte plus : 409')
    e.v('#10', b.scalar("SELECT count(*) FROM pairing_requests WHERE state = 'pending'") == 0,
        'aucune carte en attente chez l\'opérateur')
    session = Session(e, b.h, 'Station acceptée')
    ident = b.pending('Station acceptée')['id']
    r = b.operator('POST', f'/pairing/{ident}/accept', {'mountpoint': 'ESSAI54', 'code': session.code})
    e.v('#11', r.statut == 200, 'la place est rendue : nouvelle demande, acceptée (200)', (r.statut, r.j))
    try:
        session.cancel()
        refus = None
    except Abandon as x:
        refus = x
    e.v('#12', refus is not None, 'annulation d\'une demande acceptée : refusée')
    e.v('#13', refus is not None and refus.http == 409, 'refus en 409', refus)
    etat, liaison = session.poll()
    e.v('#14', etat == 'accepted', 'la demande reste acceptée', etat)
    e.v('#15', liaison is not None, 'la liaison reste remise')
    session.confirm()
    try:
        session.cancel()
        refus = None
    except Abandon as x:
        refus = x
    e.v('#16', refus is not None, 'annulation refusée aussi après confirmation')
    session = Session(e, b.h, 'Station refusée')
    ident = b.pending('Station refusée')['id']
    e.v('#17', b.operator('POST', f'/pairing/{ident}/refuse').statut == 200, 'refus de l\'opérateur : 200')
    e.v('#18', session.cancel() == 'refused', 'annulation d\'une demande refusée : sans erreur, reste « refused »')
    e.v('#19', b.pending('Station refusée').get('decided_by') == 'essai', 'décidée par l\'opérateur « essai »')
    brute = Brute(e, b.h)
    r = brute.ouvrir({'name': 'Station brute'})
    e.v('#20', r.statut == 201, 'demande d\'une Station « nue » : 201', (r.statut, r.j))
    chemin = f'/api/v1/pairing/{r.g("id")}'
    e.v('#21', brute.signee(brute.cle, 'POST', f'{chemin}/reveal', brute.corps_revelation()).statut == 200, 'révélation signée : 200')
    e.v('#22', brute.signee(Brute.autre_cle(), 'POST', f'{chemin}/withdraw', {}, nom='annulation signée par une autre clé').statut == 401,
        'annulation signée par une autre clé : 401')
    e.v('#23', brute.signee(brute.cle, 'POST', f'{chemin}/withdraw', {}, age_s=600, nom='annulation vieille de 10 min').statut == 401,
        'annulation rejouée trop tard (horodatage de 10 min) : 401')
    e.v('#24', b.pending('Station brute').get('state') == 'pending', 'la demande reste en attente')


@essai('liaison_station', 'rejeux_et_preuves_fausses_refuses_par_le_hub')
def rejeux(e):
    b = Liaison(e)
    autre = Brute.autre_cle()
    st = Brute(e, b.h)
    r = st.ouvrir({'name': 'Brute tardive'})
    e.v('#1', r.statut == 201, 'demande ouverte : 201', (r.statut, r.j))
    ident = r.g('id')
    e.sql(b.h, f"UPDATE pairing_requests SET reveal_before = now() - interval '1 second' WHERE id = '{ident}'")
    v = st.signee(st.cle, 'POST', f'/api/v1/pairing/{ident}/reveal', st.corps_revelation())
    e.v('#2', (v.statut, v.g('error')) == (409, 'too_late'), 'révélation trop tardive : 409 too_late', (v.statut, v.j))
    st = Brute(e, b.h)
    ouvert = st.ouvrir({'name': 'Brute'})
    ident = ouvert.g('id')
    reveal, suivi = f'/api/v1/pairing/{ident}/reveal', f'/api/v1/pairing/{ident}'
    e.v('#3', e.http(b.h, 'GET', suivi, tls=True).statut == 401, 'suivi sans signature : 401')
    v = st.signee(autre, 'POST', reveal, st.corps_revelation(), nom='révélation signée par une autre clé')
    e.v('#4', (v.statut, v.g('error')) == (401, 'bad_signature'), 'révélation signée par une autre clé : 401 bad_signature', (v.statut, v.j))
    v = st.signee(st.cle, 'POST', reveal, st.corps_revelation(), age_s=300, nom='révélation vieille de 5 min')
    e.v('#5', (v.statut, v.g('error')) == (401, 'bad_signature'), 'requête vieille de 5 min : 401 bad_signature', (v.statut, v.j))
    v = st.signee(st.cle, 'POST', reveal, {'station_nonce': base64.b64encode(bytes([9] * 16)).decode()},
                  nom='révélation d\'un aléa hors engagement')
    e.v('#6', (v.statut, v.g('error')) == (400, 'commit_mismatch'), 'aléa hors engagement : 400 commit_mismatch', (v.statut, v.j))
    r = b.operator('GET', '/pairing', masques=('ip',))
    e.v('#7', all(x.get('name') != 'Brute' for x in r.g('requests') or []), 'l\'opérateur n\'est pas prévenu d\'une demande pas encore révélée', r.j)
    v = st.signee(st.cle, 'POST', reveal, st.corps_revelation(), nom='révélation juste')
    e.v('#8', v.statut == 200, 'révélation juste : 200', (v.statut, v.j))
    code = v.g('code')
    e.v('#9', code == cadre.code_appairage(b.h.ca.read_text(), st.public, base64.b64encode(st.alea).decode(), ouvert.g('hub_nonce')),
        'code rendu = formule du contrat 20.2', code)
    v = st.signee(st.cle, 'POST', reveal, st.corps_revelation(), nom='révélation rejouée')
    e.v('#10', (v.statut, v.g('error')) == (409, 'bad_state'), 'révélation rejouée : 409 bad_state', (v.statut, v.j))
    e.v('#11', e.sql(b.h, "SELECT code FROM pairing_requests WHERE name = 'Brute'") == code, 'le code gardé par le hub ne change pas')
    confirm = f'/api/v1/pairing/{ident}/confirm'
    e.v('#12', st.signee(st.cle, 'POST', confirm, {}).statut == 409, 'confirmation avant acceptation : 409')
    r = b.operator('POST', f'/pairing/{ident}/accept', {'mountpoint': 'ESSAI54', 'code': b.code_of(ident)})
    e.v('#13', r.statut == 200, 'acceptation par l\'opérateur : 200', (r.statut, r.j))
    v = st.signee(autre, 'GET', suivi, nom='suivi signé par une autre clé, après acceptation')
    e.v('#14', v.statut == 401, 'suivi signé par une autre clé après acceptation : 401', v.statut)
    e.v('#15', v.g('hub') is None, 'le jeton ne sort pas', v.j)
    v = st.signee(st.cle, 'GET', suivi, nom='suivi signé par la bonne clé, après acceptation')
    e.v('#16', v.statut == 200, 'suivi signé par la bonne clé : 200', v.statut)
    e.v('#17', (v.g('hub', 'token') or '').startswith('st1.'), 'jeton st1 remis', v.j)


@essai('liaison_station', 'base_tout_juste_reliee_sans_flux_analyse_la_station_se_dit_reliee')
def base_sans_flux(e):
    b = Liaison(e)
    r = b.operator('POST', '/bases/ESSAI54/station-tokens', {'scopes': ['status:read'], 'expires_days': 1})
    e.v('#1', r.statut in (200, 201), 'jeton de station créé par l\'opérateur : 200 ou 201', (r.statut, r.j))
    jeton = r.g('token')
    # Ce que la boucle de la Station (`hub::run`) lit pour se dire « reliée » : `meta`, puis
    # `status` refusé faute d'analyse du flux. L'état qu'elle en tire s'essaie à l'étape 3.
    r = b.station(jeton, 'GET', '/api/v1/station/status')
    e.v('#2', (r.statut, r.g('code')) == (409, 'no_observation'),
        'part du hub : /station/status répond 409 no_observation tant que le flux n\'est pas analysé (la Station se dit alors « reliée » : étape 3)',
        (r.statut, r.j))
    r = b.station(jeton, 'GET', '/api/v1/meta')
    e.v('#3', r.statut == 200 and isinstance(r.j, dict), 'part du hub : /meta lu avec le jeton (ressource « meta » de la liaison)', (r.statut, r.j))


def appairage_homonyme(e, b, ici):
    avant = b.temoin_essai54('#34')
    for nom, mp in (('Base existante', 'ESSAI54'), ('Autre casse', 'essai54'), ('Archive', 'lussas')):
        st = Brute(e, b.h)
        ident, v, _ = open_reveal(e, st, {'name': nom, 'mountpoints': [mp], **ici})
        b.temoin_essai54('#35', avant)
        e.v('#51', (v.g('state'), v.g('decided_by')) == ('pending', None), 'nom pris : demande en attente')
        carte = b.pending(nom)
        motifs = (carte.get('auto_checks') or {}).get('reasons') or []
        e.v('#52', len(motifs) == 1 and 'déjà pris' in motifs[0], 'motif unique : nom déjà pris', motifs)
        e.v('#53', 'suggested_mountpoints' not in carte, 'aucune suggestion de nom')
        r = b.operator('POST', f'/pairing/{ident}/accept', {'mountpoints': [mp], 'create': True})
        b.temoin_essai54('#54', avant)
        e.v('#55', r.statut == 409, 'nom occupé sans remplacement explicite : 409', r.statut)
        etat = poll(e, st, ident)
        e.v('#56', etat.g('state') == 'pending' and etat.g('hub') is None, 'aucune liaison remise')
        e.v('#57', e.sql(b.h, """SELECT mountpoint, state FROM bases ORDER BY mountpoint""")
            == 'ESSAI54|active\nLUSSAS|archived', 'aucune création ni réactivation')
        e.v('#58', b.scalar('SELECT count(*) FROM station_tokens') == 1, 'aucun jeton supplémentaire')
        e.v('#59', b.operator('GET', '/pairing/auto').g('auto_today') == 1, 'plafond inchangé')
        e.v('#60', b.operator('POST', f'/pairing/{ident}/refuse').statut == 200, 'demande en attente refusée')

    # Le refus ne crée rien. Utiliser une base libre distincte pour éprouver
    # la confirmation, le retrait réel de l'accès et la demande suivante.
    st = Brute(e, b.h)
    ident, v, _ = open_reveal(e, st, {'name': 'Accès temporaire', 'mountpoints': ['TEMPORAIRE'], **ici})
    e.v('#36', (v.g('state'), v.g('decided_by')) == ('accepted', 'auto'), 'nom libre validé automatiquement')
    e.v('#37', poll(e, st, ident).g('hub', 'mountpoint') == 'TEMPORAIRE', 'nom de la Station repris exactement')
    e.v('#38', e.sql(b.h, "SELECT state, origin FROM bases WHERE mountpoint = 'TEMPORAIRE'") == 'validation|local',
        'nouvelle base locale en validation')
    e.v('#39', b.scalar("SELECT count(*) FROM station_tokens WHERE mountpoint = 'TEMPORAIRE' AND revoked_at IS NULL") == 1,
        'un jeton actif sur la nouvelle base')
    e.v('#40', b.scalar("""SELECT count(*) FROM moderation_log m JOIN pairing_requests p ON p.id = m.details->>'id'
        WHERE m.action = 'pairing_auto_accepted' AND m.target = 'TEMPORAIRE' AND p.name = 'Accès temporaire'
        AND p.decided_how = 'auto'""") == 1, 'accord automatique journalisé pour la bonne demande')
    # La clé du récepteur n'est mémorisée qu'à la confirmation.
    confirmation = st.signee(st.cle, 'POST', f'/api/v1/pairing/{ident}/confirm', {})
    e.v('#41', (confirmation.statut, confirmation.g('state')) == (200, 'done'), 'liaison confirmée')
    b.temoin_essai54('#42', avant)
    e.v('#43', b.operator('POST', f'/pairing/{ident}/cancel', {}).statut == 200, 'annulation de la nouvelle base')
    b.temoin_essai54('#44', avant)
    e.v('#45', e.sql(b.h, "SELECT state FROM bases WHERE mountpoint = 'TEMPORAIRE'") == 'archived',
        'la base temporaire est archivée')
    e.v('#46', b.scalar("SELECT count(*) FROM station_tokens WHERE mountpoint = 'TEMPORAIRE' AND revoked_at IS NOT NULL") == 1,
        'jeton de la nouvelle base révoqué')
    e.v('#47', b.operator('GET', '/pairing/auto').g('auto_today') == 2, 'les deux annulations comptent encore pour la journée')
    e.v('#48', b.scalar("SELECT count(*) FROM station_cles WHERE mountpoint = 'TEMPORAIRE' AND revoked_at IS NOT NULL") == 1,
        'accès de la Station effectivement retiré avant sa nouvelle demande')
    return st, avant


@essai('liaison_station', 'appairage_valide_automatiquement_selon_les_criteres')
def appairage_auto(e):
    b = Liaison(e, auto=True)
    ici = {'lat': 44.6123, 'lon': 4.4712}
    r = b.operator('GET', '/pairing/auto')
    e.v('#1', (r.statut, r.g('policy', 'enabled')) == (200, False), 'validation automatique désactivée par défaut', (r.statut, r.j))
    st = Brute(e, b.h)
    ident, v, _ = open_reveal(e, st, {'name': 'Sans robot', 'mountpoints': ['NOUVELLE0'], 'lat': 44.61, 'lon': 4.47})
    e.v('#2', v.g('state') == 'pending', 'sans validation automatique : la demande attend', v.j)
    v = poll(e, st, ident)
    e.v('#3', v.g('message') == "en attente de validation par l'administrateur", 'message lu par la Station : en attente de l\'administrateur', v.j)
    e.v('#4', v.g('decided_by') is None, 'pas encore de décision', v.j)
    e.v('#5', b.operator('POST', f'/pairing/{ident}/refuse', {'reason': 'essai : pas de robot'}).statut == 200, 'refus motivé : 200')
    v = poll(e, st, ident)
    e.v('#6', (v.g('state'), v.g('message')) == ('refused', 'refusée : essai : pas de robot'), 'la Station lit le refus et son motif', v.j)
    e.v('#7', v.g('reason') == 'essai : pas de robot', 'motif en clair', v.j)
    r = b.operator('PUT', '/pairing/auto', {'enabled': True, 'max_per_day': 0})
    e.v('#8', r.statut == 400, 'réglage hors bornes (max_per_day = 0) : 400', (r.statut, r.j))
    r = b.operator('PUT', '/pairing/auto', {'enabled': True, 'max_per_day': 5, 'max_per_ip_per_day': 5,
                                           'zone': {'lat': 44.7, 'lon': 4.6, 'radius_km': 50.0},
                                           'exclusions': ['exclue', ' ']})
    e.v('#9', r.statut == 200, 'réglage de la validation automatique : 200', (r.statut, r.j))
    e.v('#10', r.g('policy', 'exclusions') == ['exclue'], 'exclusions nettoyées', r.j)
    e.v('#11', b.scalar("SELECT count(*) FROM moderation_log WHERE action = 'pairing_auto_settings'") == 1, 'réglage journalisé')
    st = Brute(e, b.h)
    auto_id, v, _ = open_reveal(e, st, {'name': 'Station de Lussas', 'mountpoints': ['LUSSAS'],
                                       'receivers': ['UM980', 'Mosaic-X5'], **ici})
    e.v('#12', (v.g('state'), v.g('decided_by')) == ('accepted', 'auto'), 'nouvelle base dans la zone : acceptée sans humain', v.j)
    v = poll(e, st, auto_id)
    e.v('#13', v.g('message') == 'validée automatiquement', 'message : validée automatiquement', v.j)
    e.v('#14', v.g('hub', 'mountpoint') == 'LUSSAS', 'liaison remise pour LUSSAS', v.j)
    e.v('#15', e.sql(b.h, "SELECT state, lat FROM bases WHERE mountpoint = 'LUSSAS'") == 'validation|44.61',
        'base créée en validation, position arrondie au centième')
    e.v('#16', b.scalar("SELECT count(*) FROM moderation_log WHERE action = 'pairing_auto_accepted' AND target = 'LUSSAS'") == 1, 'journal')
    e.v('#17', b.scalar("SELECT count(*) FROM alerts WHERE key LIKE 'pairing-auto:%' AND resolved_at IS NULL AND level = 'warning'") == 1,
        'l\'administrateur est prévenu (alerte)')
    vue = b.pending('Station de Lussas')
    e.v('#18', (vue.get('decided_how'), (vue.get('receivers') or [None])[0]) == ('auto', 'UM980'), 'carte : décidée « auto », récepteur lu', vue)
    r = b.operator('POST', f'/pairing/{auto_id}/cancel', {'reason': 'station inconnue du réseau'})
    e.v('#19', r.statut == 200, 'annulation par l\'administrateur : 200', (r.statut, r.j))
    v = poll(e, st, auto_id)
    e.v('#20', (v.g('state'), v.g('message')) == ('refused', 'refusée : station inconnue du réseau'), 'la Station lit le motif', v.j)
    e.v('#21', v.g('hub') is None, 'plus de liaison', v.j)
    e.v('#22', b.scalar('SELECT count(*) FROM station_tokens WHERE revoked_at IS NULL') == 0, 'jeton révoqué')
    e.v('#23', b.scalar("SELECT count(*) FROM bases WHERE mountpoint = 'LUSSAS' AND state = 'archived'") == 1, 'base archivée')
    e.v('#24', b.scalar("SELECT count(*) FROM moderation_log WHERE action = 'pairing_auto_cancelled'") == 1, 'annulation journalisée')
    e.v('#25', b.operator('POST', f'/pairing/{auto_id}/cancel').statut == 409, 'déjà annulée : 409')
    # Conserver les requêtes historiques du comparateur. Le contrat du C seul
    # vérifie aussi le conflit de nom et l'accord requis après un retrait.
    seul = getattr(e.pil.args, 'c_seul', False)
    retrait = None
    if seul:
        retrait, avant = appairage_homonyme(e, b, ici)
        retrait.alea = secrets.token_bytes(16)  # Même Station, nouvelle demande.
    cas = ('Accès retiré', {'mountpoints': ['RETOUR']}, 'accès de cette Station a été retiré') if seul else (
        'Base existante', {'mountpoints': ['ESSAI54']}, 'déjà pris')
    for nom, extra, pourquoi in (('Hors zone', {'mountpoints': ['PARIS1'], 'lat': 48.85, 'lon': 2.35}, 'hors de la zone'),
                                 ('Sans position', {'mountpoints': ['NOPOS']}, 'position approchée absente'),
                                 cas,
                                 ('Station exclue', {'mountpoints': ['NOUVELLE2']}, 'exclue par la règle'),
                                 ('Sans nom de base', {}, 'nom de base')):
        extra = dict(extra, name=nom)
        if 'lat' not in extra and nom != 'Sans position':
            extra.update(ici)
        st = retrait if retrait and nom == cas[0] else Brute(e, b.h)
        ident, v, _ = open_reveal(e, st, extra)
        e.v('#26', v.g('state') == 'pending', 'hors critères : la demande attend l\'administrateur', f'{nom} : {v.j}')
        raisons = json.dumps((b.pending(nom).get('auto_checks') or {}).get('reasons'), ensure_ascii=False)
        e.v('#27', pourquoi in raisons, 'le critère manqué est dit à l\'administrateur', f'{nom} : {raisons}')
        e.v('#28', b.operator('POST', f'/pairing/{ident}/refuse').statut == 200, 'refus sans motif : 200')
        e.v('#29', poll(e, st, ident).g('message') == 'refusée : sans motif donné', 'message : refusée, sans motif donné')
    plafond = 2 if seul else 1
    r = b.operator('PUT', '/pairing/auto', {'enabled': True, 'max_per_day': plafond, 'max_per_ip_per_day': 5})
    e.v('#30', r.statut == 200, f'plafond du jour à {plafond} : 200', (r.statut, r.j))
    st = Brute(e, b.h)
    _, v, _ = open_reveal(e, st, {'name': 'Au-delà du plafond', 'mountpoints': ['NOUVELLE3'], **ici})
    e.v('#31', v.g('state') == 'pending', 'au-delà du plafond : la demande attend', v.j)
    raisons = json.dumps((b.pending('Au-delà du plafond').get('auto_checks') or {}).get('reasons'), ensure_ascii=False)
    e.v('#32', 'plafond du jour' in raisons, 'raison : plafond du jour (la validation annulée compte toujours)', raisons)
    e.v('#33', b.scalar('SELECT count(*) FROM station_tokens') == plafond, f'{plafond} jeton(s) émis en tout')
    if seul:
        e.v('#49', b.scalar('SELECT count(*) FROM station_tokens WHERE revoked_at IS NULL') == 0,
            'aucun jeton actif après les deux annulations et les refus')
        b.temoin_essai54('#50', avant)


# ---- 11/11 : le hub s'annonce ; plusieurs récepteurs d'une seule démarche

def resoudre(e, h, saisi):
    """`station_core::pairing::resolve` pour une adresse de la boucle locale : lit l'annonce
    publique là où l'utilisateur l'indique, puis vérifie que l'adresse d'appairage annoncée répond
    (certificat non vérifié ici, comme la Station : il l'est à l'appairage)."""
    from urllib.parse import urlsplit
    t = saisi.strip()
    u = urlsplit(t if '://' in t else f'http://{t}')
    hote = u.hostname

    def annonce(schema, port):
        r = e.http(h, 'GET', '/.well-known/rtkc-hub', tls=(schema == 'https'), ca=False, hote=hote,
                   port=port or (443 if schema == 'https' else 80), relever=False, delai=3)
        return r.j if 200 <= r.statut < 300 and isinstance(r.j, dict) and r.j.get('service') == 'rtkc-hub' else None

    def repond(adresse):
        a = urlsplit(adresse)
        if a.hostname != hote:
            return False   # nom annoncé inutilisable ici (hub.invalid) : la Station n'y joint personne
        return annonce('https', a.port or 443) is not None

    origines = [(u.scheme, u.port)]
    for o in (('http', None), ('https', 8443), ('https', None)):
        if o not in origines:
            origines.append(o)
    for schema, port in origines:
        v = annonce(schema, port)
        if v is None:
            continue
        essais = []
        if isinstance(v.get('pairing_url'), str):
            essais.append(v['pairing_url'].rstrip('/'))
        p = v.get('pairing_port') if isinstance(v.get('pairing_port'), int) else 8443
        if f'https://{hote}:{p}' not in essais:
            essais.append(f'https://{hote}:{p}')
        for a in essais:
            if repond(a):
                # Nom par défaut d'un hub trouvé sans nom : celui de la Station C (st_session.c).
                return {'name': (v.get('name') or 'RTKC Hub')[:120], 'host': hote, 'url': a}
    return None


@essai('liaison_station', 'la_station_trouve_le_hub_sans_connaitre_le_port')
def annonce_du_hub(e):
    h = hub_liaison(e, tls='0.0.0.0', env={'HUB_DECIPEDE_URL': 'https://127.0.0.1:{port_tls}'}, sans_base=True)
    attendu = f'https://127.0.0.1:{h.port_tls}'

    def nom_attendu(n):
        # Différence voulue (tout renommer en rtkc) : le hub C
        # annonce son nom réglable, « RTKC Hub » par défaut et sans sous-titre ; le hub Rust
        # « Hub de RTK Community — <sous-titre> ». `name` est mis de côté dans le relevé comparé et vérifié
        # ici, exactement, pour chaque côté.
        return n == 'RTKC Hub' if e.hub_c() else (n or '').startswith('Hub de RTK Community')
    for tls in (False, True):
        r = e.http(h, 'GET', '/.well-known/rtkc-hub', tls=tls, masques=('pairing_url', 'pairing_port', 'name'))
        e.note('adresse d\'appairage annoncée = HTTPS de ce hub', (r.g('pairing_url') == attendu, r.g('pairing_port') == h.port_tls))
        e.v('#1', r.g('service') == 'rtkc-hub', 'annonce publique sur les deux écouteurs : service « rtkc-hub »', (r.statut, r.j))
        e.v('#2', r.g('pairing_url') == attendu, 'adresse d\'appairage annoncée : l\'HTTPS des stations de ce hub', r.j)
        e.v('#3', nom_attendu(r.g('name')), 'nom affiché : « RTKC Hub » (hub C), « Hub de RTK Community … » (hub Rust)', r.j)
    simple = f'127.0.0.1:{h.port}'
    for saisi in (simple, f'http://{simple}', f'http://{simple}/#/bases/appairages', attendu, f'{attendu}/'):
        f = resoudre(e, h, saisi) or {}
        e.v('#4', f.get('url') == attendu, 'ce que l\'utilisateur tape ou colle mène toujours à la même adresse d\'appairage, qui répond',
            f'{saisi} : {f}')
        e.v('#5', nom_attendu(f.get('name')), 'nom du hub trouvé', f)
    # Annonce sans adresse utilisable : la Station retombe sur l'hôte joint, avec le port annoncé.
    h2 = hub_liaison(e, 'sans-adresse', tls='0.0.0.0', env={'HUB_PUBLIC_URL': 'https://hub.invalid'}, sans_base=True)
    r = e.http(h2, 'GET', '/.well-known/rtkc-hub', masques=('pairing_port', 'name'))
    e.note('nom annoncé (RTKC Hub pour le C, Hub de RTK Community … pour le Rust)', nom_attendu(r.g('name')))
    e.note('port d\'appairage annoncé = port HTTPS de ce hub', r.g('pairing_port') == h2.port_tls)
    f = resoudre(e, h2, f'127.0.0.1:{h2.port}') or {}
    e.v('#10', f.get('url') == f'https://127.0.0.1:{h2.port_tls}',
        'annonce sans adresse utilisable : hôte joint + port annoncé', (f, r.j))


@essai('liaison_station', 'trois_recepteurs_une_demarche_trois_bases_sans_saisie')
def trois_recepteurs(e):
    b = Liaison(e)
    ids, montages = ['septentrio-mosaic-x5', 'stn3-um980', 'x20p'], ['STN', 'STN2', 'STN4']
    # Corps réel de la Station (`request_extra`) pour sa configuration à trois récepteurs : position
    # approchée au centième, modèles, noms proposés (ceux de ses casters), identifiants des chaînes.
    extra = {'lat': 44.61, 'lon': 4.47, 'receivers': ids, 'mountpoints': montages, 'pipelines': ids}
    session = Session(e, b.h, 'Station du poste d’essai', extra)
    vue = b.pending('Station du poste d’essai')
    e.v('#3', 'code' not in vue, 'le code n\'est pas montré à l\'opérateur', vue)
    e.v('#4', vue.get('proposed') == montages, 'noms de base proposés repris', vue)
    e.v('#5', vue.get('pipelines') == ids, 'récepteurs (chaînes) de la démarche', vue)
    e.v('#6', vue.get('receivers') == ids, 'modèles des récepteurs lus par le hub', vue)
    ident = vue['id']
    r = b.operator('POST', f'/pairing/{ident}/accept', {'mountpoints': montages, 'code': session.code, 'create': True})
    e.v('#7', r.statut == 200, 'acceptation telle quelle, sans mot de passe à saisir : 200', (r.statut, r.j))
    e.v('#8', r.g('mountpoints') == montages, 'trois bases dans la réponse', r.j)
    e.v('#9', b.scalar("SELECT count(*) FROM bases WHERE mountpoint IN ('STN','STN2','STN4') AND state = 'validation' "
                       "AND source_password IS NOT NULL") == 3, 'trois bases créées en validation, identifiants de source générés')
    e.v('#10', b.scalar('SELECT count(*) FROM station_tokens') == 3, 'trois jetons de station')
    etat, liaison = session.poll()
    e.v('#11', etat == 'accepted', 'état « accepted »', etat)
    e.v('#12', liaison is not None, 'liaison remise')
    liaison = liaison or {'bases': []}
    e.v('#13', len(liaison['bases']) == 3, 'trois bases dans la liaison', liaison['bases'])
    for l, veut_id, veut_mp in zip(liaison['bases'], ids, montages):
        e.v('#14', l['pipeline'] == veut_id, 'chaque base nomme son récepteur', l)
        e.v('#15', l['mountpoint'] == veut_mp, 'chaque base porte son nom', l)
        mdp = e.sql(b.h, f"SELECT source_password FROM bases WHERE mountpoint = '{veut_mp}'")
        e.v('#16', (l['source'] or (None, None))[1] == mdp, 'mot de passe de source remis = celui de la base')
        e.v('#17', (l['source'] or (None, None))[0] == veut_mp, 'utilisateur de source = nom de la base')
    e.v('#18', liaison.get('caster_port') == 2101, 'port du caster du hub : 2101', liaison.get('caster_port'))
    jeton_b = liaison['bases'][1]['token'] if len(liaison['bases']) > 1 else None
    session.confirm()
    e.v('#26', b.scalar("SELECT count(*) FROM pairing_requests, jsonb_array_elements(links) l WHERE l ? 'token'") == 0,
        'jetons en clair effacés après confirmation')
    e.v('#27', session.poll()[1] is None, 'plus de liaison rendue après confirmation')
    # 5. Mode base SSR déclaré par la Station (récepteur B).
    r = b.station(jeton_b, 'GET', '/api/v1/meta', entetes={'Accept': '*/*'})
    e.v('#28', r.statut == 200, '/meta avec le jeton du récepteur B : 200', (r.statut, r.j))
    fonctions = ['ssr_mode'] if e.rust() else ['ssr_mode', 'recording']
    e.v('#29', r.g('station_features') == fonctions, 'fonctions annoncées aux Stations', r.j)
    g = b.station(jeton_b, 'GET', '/api/v1/station/generations', entetes={'Accept': '*/*'})
    e.v('#30', g.statut == 200, '/station/generations : 200', (g.statut, g.j))
    e.v('#31', g.g('base_state') == 'validation', 'base en validation', g.j)
    e.v('#32', g.g('ginan', 'base_enabled') is False, 'base pas encore donnée à Ginan', g.j)
    e.v('#33', g.g('ginan', 'running') is False, 'Ginan pas en marche sur ce hub', g.j)
    gen = g.g('source_generation')
    r = b.station(jeton_b, 'PUT', '/api/v1/station/metadata',
                  entetes={'Accept': '*/*', 'Idempotency-Key': 'c0ffee00-0000-4000-8000-000000000002', 'If-Match': str(gen)},
                  json={'api_version': '1.0', 'mountpoint': 'STN2', 'generation': gen,
                        'antenna': {'igs_type': 'TRM59800.00', 'radome': 'SCIS'}, 'ssr_mode': True})
    e.v('#34', r.statut == 200, 'métadonnées avec ssr_mode : 200', (r.statut, r.corps[:300]))
    e.v('#35', b.scalar("SELECT count(*) FROM bases WHERE mountpoint = 'STN2' AND ginan_enabled") == 1, 'base donnée à Ginan d\'office')
    e.v('#36', b.scalar("SELECT count(*) FROM moderation_log WHERE action = 'ginan_auto_enabled' AND target = 'STN2'") == 1, 'journalisé')
    g = b.station(jeton_b, 'GET', '/api/v1/station/generations', entetes={'Accept': '*/*'})
    e.v('#37', g.g('ginan', 'base_enabled') is True, 'le hub dit à la Station que Ginan a la base', g.j)


@essai('liaison_station', 'plusieurs_recepteurs_validation_automatique_ou_refus')
def plusieurs_recepteurs(e):
    b = Liaison(e, auto=True)
    s1 = Session(e, b.h, 'Refusee', {'pipelines': ['a', 'b'], 'mountpoints': ['REF1', 'REF2']})
    ident = b.pending('Refusee')['id']
    e.v('#1', b.operator('POST', f'/pairing/{ident}/refuse', {'reason': 'essai'}).statut == 200, 'refus motivé : 200')
    etat, liaison, meta = s1.poll_meta()
    e.v('#2', (etat, liaison is None) == ('refused', True), 'refusée, aucune liaison', etat)
    e.v('#3', meta['message'] == 'refusée : essai', 'message lu par la Station', meta)
    e.v('#4', b.scalar("SELECT count(*) FROM bases WHERE mountpoint LIKE 'REF%'") == 0, 'aucune base créée')
    e.v('#5', b.scalar('SELECT count(*) FROM station_tokens') == 0, 'aucun jeton émis')
    try:
        Session(e, b.h, 'Ancienne', {'receivers': [{'id': 'a', 'model': 'UM980'}, {'id': 'b', 'model': None}],
                                     'mountpoints': ['OLD1']})
        admis = True
    except Abandon as x:
        admis = str(x)
    e.v('#6', admis is True, 'corps des Stations d\'avant (récepteurs en objets) : admis', admis)
    e.v('#7', b.pending('Ancienne').get('receivers') == ['UM980', 'b'], 'modèles lus (identifiant si le modèle manque)')
    r = b.operator('PUT', '/pairing/auto', {'enabled': True, 'max_per_day': 5, 'max_per_ip_per_day': 5})
    e.v('#8', r.statut == 200, 'validation automatique activée : 200', (r.statut, r.j))
    s2 = Session(e, b.h, 'Auto', {'pipelines': ['a', 'b'], 'mountpoints': ['AUTO1', 'AUTO2']})
    etat, liaison, meta = s2.poll_meta()
    e.v('#9', etat == 'accepted', 'deux noms libres : acceptée sans humain', etat)
    e.v('#10', meta['decided_by'] == 'auto', 'décidée « auto »', meta)
    liaison = liaison or {'bases': []}
    e.v('#11', [l['mountpoint'] for l in liaison['bases']] == ['AUTO1', 'AUTO2'], 'deux bases remises', liaison['bases'])
    e.v('#12', bool(liaison['bases']) and all(l['source'] for l in liaison['bases']), 'identifiants de source pour chacune')
    s2.confirm()
    seul = getattr(e.pil.args, 'c_seul', False)
    if seul:
        avant = b.temoin_essai54('#17')
    s3 = Session(e, b.h, 'Nom pris', {'pipelines': ['a', 'b'], 'mountpoints': ['AUTO3', 'ESSAI54']})
    if seul:
        b.temoin_essai54('#18', avant)
        etat, liaison, meta = s3.poll_meta()
        e.v('#13', (etat, liaison, meta['decided_by']) == ('pending', None, None), 'lot en attente sans liaison')
        carte = b.pending('Nom pris')
        motifs = (carte.get('auto_checks') or {}).get('reasons') or []
        e.v('#28', len(motifs) == 1 and 'déjà pris' in motifs[0], 'motif unique : nom déjà pris', motifs)
        e.v('#29', 'suggested_mountpoints' not in carte, 'aucun nom suggéré')
        r = b.operator('POST', f'/pairing/{s3.id}/accept', {'mountpoints': ['AUTO3', 'ESSAI54'], 'create': True})
        b.temoin_essai54('#30', avant)
        e.v('#31', r.statut == 409, 'un nom occupé bloque tout le lot : 409', r.statut)
        e.v('#32', e.sql(b.h, 'SELECT mountpoint FROM bases ORDER BY mountpoint') == 'AUTO1\nAUTO2\nESSAI54',
            'ni base partielle ni nom suffixé')
        e.v('#33', b.scalar('SELECT count(*) FROM station_tokens') == 2, 'seul le premier lot a reçu ses jetons')
        e.v('#34', s3.poll_meta()[:2] == ('pending', None), 'le lot reste en attente')
        e.v('#35', b.operator('POST', f'/pairing/{s3.id}/refuse').statut == 200, 'refus du lot entier')
        s3 = Session(e, b.h, 'Autre lot', {'pipelines': ['a', 'b'], 'mountpoints': ['AUTO3', 'AUTO4']})
        etat, liaison, meta = s3.poll_meta()
        e.v('#36', (etat, meta['decided_by']) == ('accepted', 'auto'), 'deux noms libres validés ensemble')
        e.v('#19', [l['mountpoint'] for l in (liaison or {}).get('bases', [])] == ['AUTO3', 'AUTO4'],
            'deux noms libres remis dans l’ordre des récepteurs')
        e.v('#20', b.scalar("""SELECT count(*) FROM bases WHERE mountpoint IN ('AUTO3','AUTO4')
            AND state = 'validation' AND origin = 'local'""") == 2, 'deux nouvelles bases locales en validation')
        e.v('#21', b.pending('Autre lot').get('decided_how') == 'auto', 'décision automatique sur la carte du lot')
        s3.confirm()
        b.temoin_essai54('#27', avant)
    else:
        v = b.pending('Nom pris')
        e.v('#13', v.get('state') == 'pending', "un des noms est pris : la demande attend l'administrateur", v)
    id2 = e.sql(b.h, "SELECT id FROM pairing_requests WHERE name = 'Auto'")
    r = b.operator('POST', f'/pairing/{id2}/cancel', {})
    e.v('#14', r.statut == 200, 'annulation de la validation automatique : 200', (r.statut, r.j))
    e.v('#15', b.scalar("SELECT count(*) FROM bases WHERE mountpoint IN ('AUTO1','AUTO2') AND state = 'archived'") == 2, 'deux bases archivées')
    if seul:
        b.temoin_essai54('#22', avant)
        e.v('#16', e.sql(b.h, """SELECT mountpoint, revoked_at IS NOT NULL FROM station_tokens
            ORDER BY mountpoint""") == 'AUTO1|t\nAUTO2|t\nAUTO3|f\nAUTO4|f',
            'seuls les deux jetons du premier lot sont révoqués')
        e.v('#23', b.operator('POST', f'/pairing/{s3.id}/cancel', {}).statut == 200, 'annulation du second lot')
        b.temoin_essai54('#24', avant)
        e.v('#25', b.scalar("SELECT count(*) FROM bases WHERE mountpoint IN ('AUTO3','AUTO4') AND state = 'archived'") == 2,
            'les deux bases du second lot sont archivées')
        e.v('#26', b.scalar('SELECT count(*) FROM station_tokens WHERE revoked_at IS NOT NULL') == 4
            and b.scalar('SELECT count(*) FROM station_tokens WHERE revoked_at IS NULL') == 0, 'les quatre jetons sont révoqués')
    else:
        e.v('#16', b.scalar('SELECT count(*) FROM station_tokens WHERE revoked_at IS NULL') == 0, 'deux jetons révoqués')


# ----------------------------------------------------------------------------- complément
#
# Hors des essais Rust : pairs IPv4 vus par un écouteur « [::] » (« ::ffff:a.b.c.d »). L'écart
# trouvé sur la garde du tunnel venait de là (le hub C ramenait l'adresse à l'IPv4 dès
# l'acceptation). Aucune valeur attendue n'est écrite ici : le hub C doit répondre comme le Rust
# sur chaque usage de l'adresse du pair (HTTP des stations, mises à jour par le tunnel, mode sans
# connexion, adresse gardée avec une demande d'appairage, adresse d'une session).

@essai('complement', 'pairs_ipv4_projetes_sur_un_ecouteur_ipv6')
def pairs_projetes(e):
    if not e.pil.ipv6:
        return
    env = {'HUB_TLS_SANS': '127.0.0.1,::1'}
    h = hub_liaison(e, bind='[::]', tls='[::]', env=env,
                    sql=["INSERT INTO bases (mountpoint, origin) VALUES ('ESSAI54', 'local')"])
    admin = e.jeton_admin()
    r = e.http(h, 'POST', '/api/v1/bases/ESSAI54/station-tokens', jeton=admin, json={'scopes': ['status:read'], 'expires_days': 1})
    jeton = r.g('token')
    for pair, hote in (('127.0.0.1', None), ('::1', None), ('192.168.1.64', None), ('10.88.0.9', None), ('2001:db8::7', None)):
        e.http(h, 'GET', '/api/v1/station/status', pair=pair, jeton=jeton,
               nom=f'API des stations en HTTP depuis {pair} (écouteur [::])')
        e.http(h, 'GET', '/api/v1/station/update', pair=pair, jeton=jeton, tls=True,
               nom=f'mise à jour de la Station en HTTPS depuis {pair} (écouteur [::])')
    pairs = ('10.88.0.9', '127.0.0.1', '::1')
    for n, pair in enumerate(pairs):
        st = Brute(e, h)
        st.h = h
        r = e.http(h, 'POST', '/api/v1/pairing', tls=True, pair=pair, json=st.corps_ouverture({'name': f'Projetée {n}'}),
                   masques=('station_pub', 'commit'), nom=f'demande d\'appairage depuis {pair} (écouteur [::])')
        if getattr(e.pil.args, 'c_seul', False):
            e.v('#1', r.statut == 201, 'demande enregistrée sur l’écouteur double pile', r.statut)
    gardees = e.sql(h, "SELECT name || ' ' || peer_ip FROM pairing_requests ORDER BY name").split('\n')
    e.note('adresses gardées avec les demandes d\'appairage', gardees)
    if getattr(e.pil.args, 'c_seul', False):
        # Une connexion IPv4 arrivée sur [::] porte son adresse projetée en IPv6.
        projetes = [ip if ':' in ip else '::ffff:' + ip for ip in pairs]
        e.v('#2', gardees == [f'Projetée {i} {ip}' for i, ip in enumerate(projetes)],
            'les adresses gardées correspondent aux pairs, dans le même ordre', gardees)
    r = e.http(h, 'POST', '/api/v1/auth/login', pair='192.168.1.50', json={'username': 'admin', 'password': e.st['admin_password']})
    sessions = e.http(h, 'GET', '/api/v1/me/sessions', jeton=r.g('token'), pair='192.168.1.50', masques=('id',))
    if getattr(e.pil.args, 'c_seul', False):
        e.v('#3', sessions.statut == 200, 'la liste des sessions est disponible en double pile', sessions.statut)
    dev = hub_liaison(e, 'sans-connexion', bind='[::]', tls='[::]', auth_off=True, tls_admin='vpn', env=env, sans_base=True)
    for pair in ('127.0.0.1', '::1', '192.168.1.50', '10.88.0.7', '203.0.113.9', '2001:db8::7'):
        e.http(dev, 'GET', '/api/v1/me', pair=pair, nom=f'mode sans connexion, HTTP depuis {pair} (écouteur [::])')
        e.http(dev, 'GET', '/api/v1/me', pair=pair, tls=True, nom=f'mode sans connexion, HTTPS (garde du tunnel) depuis {pair} (écouteur [::])')


# Hors des essais Rust aussi : lectures longues (`GET /station/events` et `GET /rover/events`, où
# une Station ou un rover attend jusqu'à 60 s le prochain événement). Écart trouvé par la chaîne
# Station → hub → rover (étape 3) : dans le hub C, chaque attente occupait un des 8 fils de travail,
# donc 8 Stations ou rovers en attente bloquaient tout le hub, et un client parti gardait son fil
# jusqu'à l'échéance. Le Rust attend dans une tâche asynchrone : l'API reste disponible, et l'attente
# s'arrête quand le client part. Les seuils en secondes ci-dessous valent pour les deux hubs.

@essai('complement', 'lectures_longues_sans_bloquer_le_hub')
def lectures_longues(e):
    import socket as _socket
    import threading
    import time
    h = e.hub(sql=["INSERT INTO bases (mountpoint, origin) VALUES ('ESSAI54', 'local')"])
    admin = e.jeton_admin()
    # (jeton de 30 jours : un jeton qui expire dans la semaine reçoit un avis d'échéance de la tâche
    # horaire, lancée aussi au démarrage, à un instant propre à chaque hub)
    r = e.http(h, 'POST', '/api/v1/bases/ESSAI54/station-tokens', jeton=admin, json={'scopes': ['status:read'], 'expires_days': 30})
    station = r.g('token')
    r = e.http(h, 'POST', '/api/v1/auth/login', json={'username': 'admin', 'password': e.st['admin_password']})
    r = e.http(h, 'POST', '/api/v1/rover/devices', jeton=r.g('token'), json={'name': 'engin'}, masques=('id', 'user', 'password'))
    rover = r.g('token')

    controles = iter(('#1', '#2', '#3', '#4', '#5'))

    def controle(quoi, ok, detail):
        """Contrôle du pilote (aucun essai Rust ne porte là-dessus) : relevé et comparé entre les
        deux hubs comme une réponse, et compté comme un défaut du côté où il échoue."""
        e.note(quoi, bool(ok))
        if getattr(e.pil.args, 'c_seul', False):
            e.v(next(controles), ok, quoi, detail)
        elif not ok:
            e.defauts.append(f'{quoi} — {str(detail)[:600]}')

    def curseur(chemin, jeton):
        """Dernier événement connu, une fois la suite stable (l'alerte « aucune source » de la
        base arrive dans les premières secondes, à l'instant propre à chaque hub)."""
        vu, stable, fin = None, 0, time.time() + 20
        while time.time() < fin and stable < 3:
            x = e.http(h, 'GET', f'{chemin}?after=0&wait_s=0', jeton=jeton, relever=False)
            n = (x.j or {}).get('last_seq')
            stable = stable + 1 if n == vu else 0
            vu = n
            time.sleep(1.0)
        return vu or 0

    cs, cr = curseur('/api/v1/station/events', station), curseur('/api/v1/rover/events', rover)
    ATTENTE, N = 8, 12
    fins = {'station': [], 'rover': []}
    verrou = threading.Lock()

    def longue(qui, chemin, jeton, apres):
        t0 = time.time()
        x = e.http(h, 'GET', f'{chemin}?after={apres}&wait_s={ATTENTE}', jeton=jeton, relever=False, delai=60)
        with verrou:
            fins[qui].append((x.statut, time.time() - t0, len((x.j or {}).get('events') or []), time.time()))

    fils = [threading.Thread(target=longue, args=('station', '/api/v1/station/events', station, cs)) for _ in range(N)]
    fils += [threading.Thread(target=longue, args=('rover', '/api/v1/rover/events', rover, cr)) for _ in range(N)]
    for f in fils:
        f.start()
    time.sleep(2.0)

    def disponible(quand):
        durees = []
        for chemin, jeton in (('/health', None), ('/api/v1/bases', admin), ('/api/v1/station/status', station)):
            t0 = time.time()
            x = e.http(h, 'GET', chemin, jeton=jeton, relever=False, delai=60)
            durees.append((chemin, x.statut, round(time.time() - t0, 2)))
        controle(f'{quand} : le hub répond aux autres requêtes en moins de 2 s',
                 all(s in (200, 409) and d < 2.0 for _, s, d in durees), durees)

    disponible(f'pendant {2 * N} lectures longues en attente')
    # Un événement réveille les lectures longues du rover (message de l'opérateur à tous les appareils).
    t_msg = time.time()
    r = e.http(h, 'POST', '/api/v1/rover-messages', jeton=admin, json={'all': True, 'message': 'essai des lectures longues'},
               masques=('id', 'event_id', 'sent_at'))
    for f in fils:
        f.join()
    rv, stn = fins['rover'], fins['station']
    controle('les lectures longues du rover rendent l\'événement dans les 2,5 s qui suivent son envoi, sans attendre l\'échéance',
             r.statut == 200 and len(rv) == N and all(s == 200 and n == 1 and fin - t_msg < 2.5 for s, d, n, fin in rv),
             (r.statut, [(s, round(fin - t_msg, 1), n) for s, d, n, fin in rv]))
    controle(f'sans événement, les {N} lectures longues de la Station rendent une liste vide à l\'échéance ({ATTENTE} s), toutes ensemble',
             len(stn) == N and all(s == 200 and n == 0 and ATTENTE - 0.5 <= d <= ATTENTE + 2.5 for s, d, n, fin in stn),
             [(s, round(d, 1), n) for s, d, n, fin in stn])

    # Clients partis avant l'échéance : leurs attentes ne retiennent ni le hub ni son arrêt.
    prises = []
    for chemin, jeton, apres in (('/api/v1/station/events', station, cs), ('/api/v1/rover/events', rover, cr + 1)):
        for _ in range(N):
            s = _socket.create_connection(('127.0.0.1', h.port), timeout=10)
            s.sendall(f'GET {chemin}?after={apres}&wait_s=60 HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer {jeton}\r\n\r\n'.encode())
            prises.append(s)
    time.sleep(2.0)
    for s in prises:
        s.close()
    time.sleep(2.0)
    disponible(f'après le départ de {2 * N} clients en pleine lecture longue')
    t0 = time.time()
    code = h.arreter()
    duree = time.time() - t0
    controle('le hub s\'arrête en moins de 8 s après le départ de ces clients', code in (0, -15) and duree < 8.0,
             (code, round(duree, 1)))


# Hors des essais Rust encore : une version de la Station de plus de 16 Mio. Écart trouvé par la mise
# à jour de bout en bout (étape 3) : le hub C acceptait la version au dépôt (256 Mio permis, comme le
# Rust), puis répondait « binaire absent » (404) à la Station qui venait la chercher, parce que ses
# tampons étaient plafonnés à 16 Mio par défaut. La Station C compilée avec ses contrôles fait 20 Mo.

@essai('complement', 'version_de_la_station_de_plus_de_16_mio')
def grosse_version(e):
    import hashlib
    import essai_publication as pub
    h = e.hub(env={'ESSAI_PUBLICATION': pub.PUBLIQUE}, sql=["INSERT INTO bases (mountpoint, origin, state) VALUES ('ESSAI54', 'local', 'active')"])
    r = e.http(h, 'POST', '/api/v1/auth/login', json={'username': 'admin', 'password': e.st['admin_password']})
    admin = r.g('token')
    r = e.http(h, 'POST', '/api/v1/bases/ESSAI54/station-tokens', jeton=admin,
               json={'scopes': ['status:read', 'telemetry:write'], 'expires_days': 30})
    station = r.g('token')
    binaire = (b'\x7fELF' + bytes(range(256)) * 80000)[:20 * 1024 * 1024 + 123]
    empreinte = hashlib.sha256(binaire).hexdigest()
    doc = pub.preuve(version='9.9.9', arch='x86_64-gnu', fichier=binaire)
    e.preuve_publication = doc
    temps = ('signature', 'signing_key', 'published_at_utc', 'published_at', 'hub_instance_id', 'at_utc', 'not_before_utc',
             'not_after_utc', 'created_at', 'updated_at')
    r = e.http(h, 'POST', '/api/v1/updates/releases/upload', jeton=admin, corps=binaire, delai=180, masques=temps,
               entetes={'X-Version': '9.9.9', 'X-Edition': 'station', 'X-Arch': 'x86_64-gnu',
                        'X-Project-Manifest': pub.b64(json.dumps(doc).encode())})
    version = r.g('id')
    if e.hub_c():
        if r.statut != 200 or r.g('manifest', 'project') != doc:
            e.defauts.append('la preuve du fichier de plus de 16 Mio ne correspond pas au dépôt')
        contact = e.http(h, 'GET', '/api/v1/station/update', jeton=station, relever=False)
        if contact.statut != 204:
            e.defauts.append(f'premier contact avant le plan : HTTP {contact.statut}')
    # (plan ouvert depuis le début du jour, pour sept jours : les mêmes dates sur les deux hubs)
    import datetime
    jour = datetime.datetime.now(datetime.timezone.utc).date()
    minuit = e.pil.ports.setdefault('minuit-deploiement', f'{jour:%Y-%m-%d}T00:00:00Z')
    gel = getattr(e.pil, 'gel', {}).get('minuit-deploiement')
    if gel and gel != minuit:
        # Rejeu d'une référence figée : le plan du hub C s'ouvre au début du jour du rejeu (voir
        # verif_integration.VALEURS_DU_MOMENT), sinon il serait fermé sept jours après le gel. Ses
        # trois formes, rendues ou gardées par le hub, sont ramenées à celles du gel avant la
        # comparaison : début (at_utc, not_before_utc), fin à sept jours (not_after_utc) et
        # jour/mois du message « entre JJ/MM 00:00 et ».
        def formes(debut):
            d = datetime.date.fromisoformat(debut[:10])
            return (f'{d:%Y-%m-%d}T00:00:00Z', f'{d + datetime.timedelta(days=7):%Y-%m-%d}T00:00:00Z',
                    f'entre {d:%d/%m} 00:00 et ')
        e.equivalences.update(zip(formes(minuit), formes(gel)))
    e.http(h, 'POST', '/api/v1/updates/rollouts', jeton=admin, masques=('created_at', 'updated_at'),
           json={'release_id': version, 'select': {'mountpoints': ['ESSAI54']}, 'batches': [{'at_utc': minuit}],
                 'jitter_min': 0, 'window_min': 10080})
    r = e.http(h, 'GET', '/api/v1/station/update', jeton=station,
               masques=('signature', 'signing_key', 'published_at_utc', 'hub_instance_id'))
    url = r.g('release', 'url') or '/api/v1/station/update/1/binary'

    numeros = iter(('#1', '#2', '#3'))

    def telechargement(quoi, chemin, jeton, attendu, entetes=None):
        """Téléchargement relevé par son statut, ses en-têtes utiles, sa longueur et son empreinte
        (comparés entre les deux hubs) ; défaut du côté où le contenu n'est pas celui déposé."""
        x = e.http(h, 'GET', chemin, jeton=jeton, entetes=entetes, relever=False, delai=180)
        corps = x.corps if isinstance(x.corps, bytes) else str(x.corps or '').encode('latin-1', 'replace')
        e.note(quoi, {'statut': x.statut, 'longueur': len(corps), 'sha256': hashlib.sha256(corps).hexdigest(),
                      'en-têtes': {k: x.h(k) for k in ('content-type', 'content-length', 'accept-ranges', 'etag',
                                                       'content-range', 'content-disposition')}})
        if getattr(e.pil.args, 'c_seul', False):
            e.v(next(numeros), corps == attendu and x.statut == (206 if entetes else 200),
                quoi, (x.statut, len(corps)))
        elif corps != attendu:
            e.defauts.append(f'{quoi} : {x.statut}, {len(corps)} octets reçus au lieu de {len(attendu)} — {corps[:200]!r}')

    telechargement('la Station télécharge sa nouvelle version (20 Mio)', url, station, binaire)
    telechargement('reprise d\'un téléchargement interrompu (Range)', url, station, binaire[17_000_000:],
                   entetes={'Range': 'bytes=17000000-'})
    telechargement('l\'opérateur télécharge la version déposée', f'/api/v1/updates/releases/{version}/binary', admin, binaire)
    e.note('empreinte annoncée à la Station', r.g('release', 'sha256') == empreinte)
    if getattr(e.pil.args, 'c_seul', False):
        e.v('#4', r.g('release', 'sha256') == empreinte, 'empreinte annoncée à la Station')
    if e.hub_c() and r.g('release', 'manifest', 'project') != doc:
        e.defauts.append('la Station ne retrouve pas la preuve du dépôt dans son offre')


def avec_preuve_publication(temoin, doc):
    """Ajouter à une copie du témoin les trois occurrences attendues de la preuve
    fabriquée avant le dépôt. Le relevé du C et la référence sur disque restent intacts."""
    from copy import deepcopy
    from types import SimpleNamespace
    ref = SimpleNamespace(releve=deepcopy(temoin.releve), bases=deepcopy(temoin.bases))
    vue = cadre.masquer_valeurs(doc, cles_en_plus={'signature'})
    for route, champ in (('POST /api/v1/updates/releases/upload', None), ('GET /api/v1/station/update', 'release')):
        for nom, rep in ref.releve:
            if nom == route:
                corps = rep['corps']
                manifest = (corps[champ] if champ else corps)['manifest']
                manifest.setdefault('project', vue)
    lignes = ref.bases['hub']['update_releases']
    for i, ligne in enumerate(lignes):
        entree = json.loads(ligne)
        entree['manifest'].setdefault('project', doc)
        lignes[i] = json.dumps(entree, sort_keys=True, ensure_ascii=False)
    return ref
