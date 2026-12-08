# Station pairing browser coordination / Coordination de l’interface d’appairage

FR : Les actions démarrer/annuler/redémarrer attendent le suivi déjà en cours avant
leur envoi. Une génération locale invalide immédiatement la réponse de suivi
ancienne ; les clics répétés sont ignorés pendant une action. Un code actif reste
visible durant le suivi sans nouveau code et disparaît à la fin ou à l’annulation.
Un délai15s borne chaque requête ; son expiration signale un résultat inconnu,
jamais un échec certain côté serveur. Aucune action d’écriture n’est rejouée
implicitement après une erreur. Le test Node utilise des doublures DOM/API ; ce
n’est pas une qualification navigateur complète ni un appairage matériel.

EN: Start/cancel/restart actions await any in-flight poll before sending. A local
generation immediately invalidates stale poll replies; repeated clicks are ignored
while an action runs. The active code remains visible during polling without a new
code and is cleared on termination/cancellation. Requests have a15s deadline;
timeout means unknown outcome, not proof of server failure. Writes are never
implicitly retried after errors. The Node test uses DOM/API substitutes, not full
browser or hardware pairing qualification.
