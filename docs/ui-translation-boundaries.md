# Translation boundaries / Limites de traduction

FR : La traduction des interpolations HTML ne s’applique qu’au texte visible et
aux attributs lisibles title, placeholder, aria-label et alt. Les href, identifiants,
valeurs de formulaires, classes et commandes restent identiques dans toutes les
langues. Défaut reproduit : le lien #/connexion devenait #/connection en anglais.
L’échappement HTML reste appliqué indépendamment de la traduction. Le test inclut
attributs répartis entre interpolations, guillemets et texte contenant >.

EN: HTML interpolation translation applies only to visible text and readable title,
placeholder, aria-label and alt attributes. Links, identities, form values, classes
and commands remain identical in every language. Reproduced defect: #/connexion
became #/connection in English. HTML escaping still applies independently of
translation. Tests include split interpolated attributes, quotes and > in text.
