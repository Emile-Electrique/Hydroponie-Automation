# BOM interactive : installation et utilisation

**[Ouvrir la BOM de la V2](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit)** · Script : [`bom_v2.gs`](bom_v2.gs)

## Installer (une seule fois, environ 3 minutes)

1. Ouvrir la feuille, dans le navigateur où le compte Google est déjà connecté.
2. Menu **Extensions → Apps Script**.
3. Effacer le contenu de l'éditeur, y coller **tout** le fichier [`bom_v2.gs`](bom_v2.gs), puis enregistrer (Ctrl + S).
4. En haut, choisir la fonction **`construireBom`**, puis cliquer sur **Exécuter**.
5. Google demande une autorisation. Comme le script est personnel, il affiche « Google n'a pas validé cette application » : choisir **Paramètres avancés**, puis **Accéder à… (non sécurisé)**. C'est normal pour un script qu'on a collé soi-même. Ne pas le faire pour un script dont on ignore l'origine.
6. Revenir à la feuille et **recharger la page**. Le menu **BOM** apparaît.
7. Optionnel : **BOM → Activer la vérification quotidienne**.

Le script demande trois accès : modifier **cette feuille seulement**, ouvrir les pages des fournisseurs, et s'exécuter chaque matin si on l'active.

**Pour que les visiteurs de GitHub voient la feuille** : *Partager → Accès général → Tous les utilisateurs disposant du lien → Lecteur*. Les prix deviennent alors publics. Donner l'accès **Éditeur** seulement aux contributeurs.

## Utiliser

| Pour… | Faire |
|---|---|
| Ajouter une pièce | Remplir la première ligne vide. Les indicateurs se calculent seuls. |
| Vérifier une pièce à la main | Ouvrir le lien, choisir le **stock constaté** et saisir le **prix**. La date se remplit seule. |
| Vérifier tous les liens | Menu **BOM → Vérifier les liens maintenant** |
| Calculer pour plusieurs machines | Onglet **Résumé**, *Nombre de machines* |
| Savoir quoi faire | Onglet **Résumé**, *Pièces à traiter* |

Les colonnes à **en-tête gris** sont calculées : ne pas les modifier.

## Les indicateurs

| Couleur | Signification |
|---|---|
| 🟢 | À jour |
| 🟡 | Stock faible |
| 🟠 | À revoir : vérification trop ancienne (30 jours par défaut), prix différent sur le site, lien douteux |
| 🔴 | Bloquant : lien mort, rupture, pièce discontinuée, prix manquant |
| ⚪ | Pas encore vérifié |

La mention **(auto)** signifie que la valeur a été lue sur le site du fournisseur. Une vérification manuelle récente a toujours priorité.

## Ce qui est automatique, selon le fournisseur

Testé le 2026-12-13 depuis un ordinateur. Le résultat peut varier depuis les serveurs de Google : en cas de refus, l'indicateur passe simplement en mode manuel.

| Fournisseur | Lien mort | Stock | Prix |
|---|:-:|:-:|:-:|
| DFRobot, Adafruit | ✅ | ✅ | ✅ |
| LCSC | ✅ | ✅ | Manuel (le site publie son prix de gros) |
| Digi-Key, Mouser, RobotShop | Manuel | Manuel | Manuel (ces sites refusent les vérifications) |
| **Amazon** | Manuel | Manuel | Manuel |
| Autres | ✅ | Si le site le publie | Si le site le publie |

Un site en mode manuel n'est jamais affiché « mort » par erreur : il passe au vert quand quelqu'un l'a vérifié récemment. La liste des sites à ne pas interroger se modifie dans l'onglet Résumé.

## Copie dans le dépôt

La feuille est la **version de travail**. Pour garder une trace datée, par exemple avant une commande ou une révision : ouvrir l'onglet *BOM V2*, puis *Fichier → Télécharger → CSV*, et remplacer [`nomenclature_machine.csv`](../nomenclature_machine.csv).
