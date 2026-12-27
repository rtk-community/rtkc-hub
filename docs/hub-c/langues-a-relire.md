# Langues de l'interface : textes à faire relire

Audit des casters, A5 (décision du propriétaire du 15/12/2026). Le hub (et la page d'état publique)
s'affiche en français, en anglais, et désormais aussi en **espagnol**, **allemand** et **italien**,
mais **seulement** pour :

- la page d'état publique des points de montage (`/points-de-montage?lang=es|de|it`, hub C) ;
- l'écran de connexion du back-office (`crates/hub/static/i18n/es.json`, `de.json`, `it.json`).

Tout le reste de l'interface reste en anglais pour ces trois langues.

**Aucun de ces textes n'a été relu par un locuteur natif.** Ils ont été écrits par un agent (agent).
Merci de les faire relire : corriger directement dans `c/rtkc-hub/src/etat_public.c` (table
`TEXTES`) et dans les fichiers `i18n/*.json`, puis cocher la colonne « relu » ci-dessous avec le nom
du relecteur et la date. `scripts/test-hub-langues.cjs` vérifie que chaque texte des dictionnaires
figure dans cette liste.

## Comment la langue est choisie

- Rien ne change pour qui ne choisit pas : français si le navigateur est en français, anglais sinon.
  L'espagnol, l'allemand et l'italien ne sont **jamais** devinés du navigateur.
- Écran de connexion : une liste « Langue » (noms des langues écrits dans leur propre langue). Le
  choix est gardé dans le navigateur (`rtkc.lang`), comme le bouton FR/EN existant.
- Page d'état publique : liens de langue en bas de page ; sans `?lang=` : français.
- Avec le hub Rust, `/i18n/es.json`, `de.json`, `it.json` répondent 404 : l'écran reste en anglais.

## Page d'état publique (`c/rtkc-hub/src/etat_public.c`)

| Texte | Français (source) | Español | Deutsch | Italiano | relu |
| --- | --- | --- | --- | --- | --- |
| `TITRE` | État des points de montage | Estado de los puntos de montaje | Status der Mountpoints | Stato dei mountpoint | non |
| `INTRO` | Bases de ce caster et ce qu’elles diffusent. Page publique, mise à jour toutes les 30 secondes. | Estaciones base de este caster y lo que difunden. Página pública, actualizada cada 30 segundos. | Basisstationen dieses Casters und was sie senden. Öffentliche Seite, alle 30 Sekunden aktualisiert. | Stazioni base di questo caster e ciò che trasmettono. Pagina pubblica, aggiornata ogni 30 secondi. | non |
| `MAJ` | Mise à jour : | Actualizado: | Aktualisiert: | Aggiornato: | non |
| `EN_LIGNE_TOTAL` | en ligne | en línea | online | in linea | non |
| `COL_MP` | Point de montage | Punto de montaje | Mountpoint | Mountpoint | non |
| `COL_ID` | Identifiant | Identificador | Kennung | Identificativo | non |
| `COL_PAYS` | Pays | País | Land | Paese | non |
| `COL_ETAT` | État | Estado | Status | Stato | non |
| `COL_AGE` | Âge des données | Antigüedad de los datos | Alter der Daten | Età dei dati | non |
| `COL_DEBIT` | Débit | Tasa de datos | Datenrate | Velocità dati | non |
| `COL_MSG` | Messages RTCM | Mensajes RTCM | RTCM-Nachrichten | Messaggi RTCM | non |
| `COL_CONST` | Constellations | Constelaciones | Konstellationen | Costellazioni | non |
| `COL_POS` | Position (à 1 km près) | Posición (con 1 km de precisión) | Position (auf 1 km genau) | Posizione (con precisione di 1 km) | non |
| `EN_LIGNE` | en ligne | en línea | online | in linea | non |
| `HORS_LIGNE` | hors ligne | fuera de línea | offline | fuori linea | non |
| `JAMAIS` | jamais | nunca | nie | mai | non |
| `AUCUNE_BASE` | Aucune base n’est publiée pour l’instant. | Todavía no se ha publicado ninguna estación base. | Noch ist keine Basisstation veröffentlicht. | Nessuna stazione base è ancora pubblicata. | non |
| `VIE_PRIVEE` | Aucune donnée personnelle sur cette page : ni rover, ni adresse IP, ni compte. Seules les bases dont le propriétaire a donné son accord sont montrées ; leurs positions sont arrondies à une grille d’environ 1 km. | Ningún dato personal en esta página: ni rover, ni dirección IP, ni cuenta. Solo se muestran las estaciones base cuyo propietario ha dado su consentimiento; sus posiciones se redondean a una cuadrícula de aproximadamente 1 km. | Keine personenbezogenen Daten auf dieser Seite: kein Rover, keine IP-Adresse, kein Konto. Es werden nur Basisstationen gezeigt, deren Eigentümer zugestimmt hat; ihre Positionen sind auf ein Raster von etwa 1 km gerundet. | Nessun dato personale in questa pagina: nessun rover, nessun indirizzo IP, nessun account. Sono mostrate solo le stazioni base il cui proprietario ha dato il consenso; le loro posizioni sono arrotondate a una griglia di circa 1 km. | non |
| `LICENCE` | Logiciel libre, licence AGPL-3.0 | Software libre, licencia AGPL-3.0 | Freie Software, Lizenz AGPL-3.0 | Software libero, licenza AGPL-3.0 | non |
| `CODE_SOURCE` | Code source | Código fuente | Quellcode | Codice sorgente | non |
| `LANGUE` | Langue | Idioma | Sprache | Lingua | non |
| `UNITE_JOUR` | j | d | T | g | non |

Noms des langues dans la liste : Français, English, Español, Deutsch, Italiano. Virgule décimale
pour es, de, it (`3,2 kbit/s`). Unité de jour : `d` (es), `T` (de), `g` (it).

## Écran de connexion (`crates/hub/static/i18n/`)

| Français (source) | Español | Deutsch | Italiano | relu |
| --- | --- | --- | --- | --- |
| le serveur Ntrip de Centipède RTK | el servidor Ntrip de Centipède RTK | der Ntrip-Server von Centipède RTK | il server Ntrip di Centipède RTK | non |
| Nom d’utilisateur | Nombre de usuario | Benutzername | Nome utente | non |
| Mot de passe | Contraseña | Passwort | Password | non |
| Code de double authentification (ou code de secours) | Código de doble autenticación (o código de respaldo) | Code der Zwei-Faktor-Authentifizierung (oder Notfallcode) | Codice di autenticazione a due fattori (o codice di riserva) | non |
| Se connecter | Iniciar sesión | Anmelden | Accedi | non |
| Mot de passe oublié ? | ¿Ha olvidado la contraseña? | Passwort vergessen? | Password dimenticata? | non |
| Un mot de passe est gardé sous une forme qu’on ne peut pas relire : on ne le retrouve pas, on le | Una contraseña se guarda de una forma que no se puede volver a leer: no se recupera, se | Ein Passwort wird in einer Form gespeichert, die nicht zurückgelesen werden kann: Man findet es nicht wieder, man | Una password è conservata in una forma che non si può rileggere: non si recupera, si | non |
| remplace | sustituye | ersetzt es | sostituisce | non |
| Sur la machine du hub | En la máquina del hub | Auf dem Rechner des Hubs | Sulla macchina dell’hub | non |
| (toujours possible) : | (siempre posible): | (immer möglich): | (sempre possibile): | non |
| dans le dossier du hub. La commande demande le nouveau mot de passe, ou en génère un et l’affiche une fois ; toutes les sessions du compte sont déconnectées. | en la carpeta del hub. El comando pide la nueva contraseña, o genera una y la muestra una sola vez; todas las sesiones de la cuenta se cierran. | im Ordner des Hubs. Der Befehl fragt nach dem neuen Passwort oder erzeugt eines und zeigt es einmal an; alle Sitzungen des Kontos werden abgemeldet. | nella cartella dell’hub. Il comando chiede la nuova password, oppure ne genera una e la mostra una sola volta; tutte le sessioni dell’account vengono disconnesse. | non |
| Par courriel | Por correo electrónico | Per E-Mail | Per e-mail | non |
| : un lien valable 30 minutes, à usage unique, envoyé à l’adresse enregistrée sur le compte. | : un enlace válido durante 30 minutos, de un solo uso, enviado a la dirección registrada en la cuenta. | : ein 30 Minuten gültiger Einmal-Link, gesendet an die im Konto hinterlegte Adresse. | : un link valido 30 minuti, monouso, inviato all’indirizzo registrato sull’account. | non |
| Identifiant ou adresse de courriel | Identificador o dirección de correo electrónico | Kennung oder E-Mail-Adresse | Identificativo o indirizzo e-mail | non |
| Envoyer le lien | Enviar el enlace | Link senden | Invia il link | non |
| Le courriel n’est pas réglé sur ce hub : seule la voie de la machine est possible. | El correo electrónico no está configurado en este hub: solo es posible la vía de la máquina. | E-Mail ist auf diesem Hub nicht eingerichtet: Nur der Weg über den Rechner ist möglich. | L’e-mail non è configurata su questo hub: è possibile solo la via della macchina. | non |
| Indiquez l’identifiant ou l’adresse du compte. | Indique el identificador o la dirección de la cuenta. | Geben Sie die Kennung oder die Adresse des Kontos an. | Indicare l’identificativo o l’indirizzo dell’account. | non |
| Langue | Idioma | Sprache | Lingua | non |

Points d'attention pour la relecture :

- « Un mot de passe est gardé … on le » + « **remplace** » : la phrase est coupée en deux morceaux
  (le second en gras) ; la traduction doit rester lisible une fois les deux recollés.
- `Sur la machine du hub` + `(toujours possible) :` + commande + `dans le dossier du hub…` : même chose.
- Ponctuation : pas d'espace avant « : » ou « ? » en es, de, it (« ¿ » en espagnol).

