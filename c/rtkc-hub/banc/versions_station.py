# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrat 17. Rejouer mises_a_jour avec la signature du projet, sans regeler le témoin."""
import json


ANCIEN = ('les stations ne suivent pas encore un changement de clé : chacune devra '
          'recevoir la nouvelle clé à la main ({"force": true} pour confirmer)')
NOUVEAU = ('depuis la version 1.0.0-rc.1, les Stations qui connaissent la clé actuelle suivent '
           'le changement après vérification ({"force": true} pour confirmer)')
FICHIER = 'updates/master/2.0.0/x86_64-musl/rtkc-station'
DEPOT = '/api/v1/updates/releases/upload'
# Numéros à partir de zéro, comme les clés rN de la référence. Vérifier la
# version par sa place dans le scénario, sans la déduire de la réponse du C.
DEPOTS = {21: '1.2.3', 23: '1.2.4-rc1', 24: '2.0.0', 135: '1.3.0'}
PREUVES = {**DEPOTS, 26: '1.2.3', 93: '1.2.3', 94: '1.2.3', 95: '2.0.0', 132: '2.0.0'}


def environnement():
    from essai_publication import PUBLIQUE
    return {'ESSAI_PUBLICATION': PUBLIQUE, 'BANC_CONTACTS_PUBLICATION': '1'}


def preparation(sql):
    return sql.replace("('DELTA', 'master', 'x86_64-musl'", "('DELTA', 'station', 'x86_64-musl'")


def fichier(nom):
    return nom.replace('updates/master/', 'updates/station/') if nom == FICHIER else nom


def depot(req, i, corps, pieces, envoyer):
    from essai_publication import preuve, b64
    entetes = dict(req['entetes'])
    version = entetes['X-Version'].strip()
    arch = entetes['X-Arch'].strip()

    def signer(edition):
        doc = preuve(version, arch, fichier=corps, edition=edition)
        h = {**entetes, 'X-Project-Manifest': b64(json.dumps(doc, ensure_ascii=False).encode())}
        return doc, dict(req, entetes=h)

    if i == 24:
        # L'édition retirée doit être refusée même si elle est signée.
        if entetes['X-Edition'] != 'master' or arch != 'x86_64-musl':
            raise ValueError('dépôt historique inattendu')
        refus = envoyer(signer('master')[1])
        if (refus['statut'] != 400 or json.loads(refus['corps']).get('error') !=
                'signature officielle du projet absente, invalide ou destinée à un autre programme'):
            raise ValueError('refus de l’ancienne édition non prouvé')
        entetes['X-Edition'] = 'station'
    doc, signee = signer('station')
    if i != 22:  # le doublon ne doit pas remplacer la preuve en mémoire
        if DEPOTS.get(i) != version:
            raise ValueError('version déposée inattendue')
        pieces[version] = doc
    return signee


def controle_http(i, rep, pieces):
    """Après la vérification de la signature du hub, contrôler octet par octet
    le champ ajouté avant les masques de texte. Le reste est comparé tel quel."""
    if i not in PREUVES or rep['statut'] != 200:
        return rep
    piece = pieces[PREUVES[i]]
    contenu = json.loads(rep['corps'])
    enveloppe = contenu['release'] if i in (93, 94, 95, 132) else contenu
    if enveloppe.get('manifest', {}).get('project') != piece:
        raise ValueError(f'r{i} : preuve officielle différente ou hors du manifeste')
    if i == 26:  # téléchargement signed.json indenté de deux espaces
        texte = json.dumps(piece, sort_keys=True, ensure_ascii=False, indent=2)
        bloc = ',\n    "project": ' + texte.replace('\n', '\n    ')
    else:
        bloc = ',"project":' + json.dumps(piece, sort_keys=True, ensure_ascii=False, separators=(',', ':'))
    b = bloc.encode()
    if rep['corps'].count(b) != 1:
        raise ValueError(f'r{i} : preuve officielle différente, absente ou répétée')
    return dict(rep, corps=rep['corps'].replace(b, b'', 1))


def controle_sql(lignes, pieces):
    for ligne in lignes:
        manifeste = ligne['manifest']
        version = ligne['version']
        if version not in pieces or manifeste.get('project') != pieces[version]:
            raise ValueError('preuve officielle différente ou absente dans update_releases')
        del manifeste['project']


def reference(i, rep):
    """Traduire exclusivement la copie Rust. Les champs et l'ordre du C restent exigés."""
    if i in (24, 25, 32, 74, 75, 95, 119, 121, 122, 131, 132):
        def edition(x):
            if isinstance(x, list):
                return [edition(y) for y in x]
            if isinstance(x, dict):
                return {k: 'station' if k == 'edition' and y == 'master' else edition(y) for k, y in x.items()}
            if x == '2.0.0 (master, x86_64-musl)':
                return '2.0.0 (station, x86_64-musl)'
            return x

        rep = dict(rep, corps=edition(rep['corps']))
        if 'texte' in rep:
            rep['texte'] = rep['texte'].replace('"edition":"master"', '"edition":"station"')
        if i in (32, 122):
            # Les effectifs restent classés par édition, puis par architecture.
            rep['corps'].sort(key=lambda row: (row['edition'], row['arch']))
    if i in (9, 25, 131):
        corps = dict(rep['corps'], receiver_firmware=False)
        corps['releases'] = [dict(ligne, official=True) for ligne in corps['releases']]
        rep = dict(rep, corps=corps)
        if 'texte' in rep:
            rep['texte'] = rep['texte'].replace('"releases":', '"receiver_firmware":false,"releases":')
    if i == 129:
        if rep['corps']['error'] != ANCIEN:
            raise ValueError('ancien texte de changement de clé inconnu')
        rep = dict(rep, corps=dict(rep['corps'], error=NOUVEAU))
    return rep


def reference_sql(base):
    copie = dict(base)
    for t in ('alerts', 'moderation_log', 'station_versions', 'update_releases', 'update_rollouts'):
        def traduire(ligne):
            for motif in ('"edition": "master"', '2.0.0 (master, x86_64-musl)', 'master/2.0.0/x86_64-musl',
                          'Version de Station publiée : master 2.0.0 (x86_64-musl)'):
                ligne = ligne.replace(motif, motif.replace('master', 'station'))
            return ligne
        copie[t] = sorted(traduire(ligne) for ligne in base[t])
    return copie
