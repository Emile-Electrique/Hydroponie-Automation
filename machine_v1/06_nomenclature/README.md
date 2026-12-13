# V1 · 06 · Nomenclature (BOM)

La nomenclature est la **liste de tout ce qu'il faut acheter ou fabriquer** pour construire une machine. Chaque ligne doit permettre à quelqu'un qui ne connaît pas le projet de commander la bonne pièce.

| Fichier | Contenu |
|---|---|
| [`nomenclature_machine.csv`](nomenclature_machine.csv) | **Nomenclature de niveau machine** : électronique, capteurs, actionneurs, câblage, boîtier, hydraulique, consommables, options |
| [`nomenclature_carte_controle.csv`](nomenclature_carte_controle.csv) | Détail de la carte de contrôle (ligne `ELE-001`), avec les références LCSC et fabricant |
| [`fournisseurs.csv`](../../08_production/fournisseurs.csv) | Fournisseurs habituels, délais, remarques |

GitHub affiche les fichiers `.csv` sous forme de tableau consultable. Pour les modifier, utiliser un tableur (voir plus bas) ou un éditeur de texte.

## Structure

```
Machine (nomenclature_machine.csv)
├── ELE-001  Carte de contrôle assemblée ──► nomenclature_carte_controle.csv
├── ELE-002…  Électronique et alimentation
├── CAP-xxx   Capteurs
├── ACT-xxx   Actionneurs
├── CAB-xxx   Câblage et connectique
├── MEC-xxx   Boîtier et pièces fabriquées
├── QUI-xxx   Quincaillerie
├── HYD-xxx   Hydraulique
├── CON-xxx   Consommables (mise en service et étalonnage)
└── OPT-xxx   Options (ex. lampe à spectre dynamique)
```

### Identifiants
- Format `CAT-nnn` : catégorie sur 3 lettres et numéro séquentiel.
- Un identifiant n'est **jamais réutilisé**. Une pièce abandonnée garde sa ligne avec le statut « Retiré ».
- Ces identifiants servent de lien avec les autres sections : registre des dépenses (colonne *Réf. nomenclature*), procédure d'assemblage, dossier de chaque machine.

### Colonnes de `nomenclature_machine.csv`

| Colonne | Contenu |
|---|---|
| ID | Identifiant unique `CAT-nnn` |
| Catégorie | Électronique, Capteurs, Actionneurs, etc. |
| Désignation | Description claire, avec les caractéristiques qui comptent (tension, courant, dimensions) |
| Qté / Unité | Quantité **pour une machine** (u, m, kg, lot) |
| Fabricant / Réf. fabricant | La référence qui identifie la pièce sans ambiguïté |
| Fournisseur suggéré / Réf. fournisseur / Lien | Où la commander |
| Prix unitaire (CAD) / Date du prix | Prix constaté et date (les prix changent) |
| Statut | Voir ci-dessous |
| Remplacement possible | Pièce équivalente si la première est introuvable |
| Remarques | Points de vigilance, lien vers un point ouvert |

### Statuts

| Statut | Signification |
|---|---|
| **Validé** | Pièce en service sur un prototype, référence confirmée |
| **À confirmer** | Pièce utilisée, mais référence exacte ou caractéristique à vérifier |
| **À choisir** | Besoin identifié, pièce pas encore sélectionnée |
| **Option** | Non nécessaire au fonctionnement de base |
| **Hors machine** | Nécessaire à l'installation mais non fourni avec la machine (sauf entente) |
| **Retiré** | Plus utilisé (ligne conservée pour l'historique) |

## Commander les pièces pour *N* machines

1. Filtrer les lignes dont le statut est **Validé** ou **À confirmer**, et lever les « À confirmer » avant une commande de série.
2. Multiplier les quantités par *N*, et ajouter une marge sur les petites pièces (≈ 10 % pour la quincaillerie et le câblage).
3. Regrouper les commandes par fournisseur ([fournisseurs.csv](../../08_production/fournisseurs.csv)) pour réduire les frais de livraison.
4. Commander la carte de contrôle chez JLCPCB (voir [la marche à suivre](../03_electrique/carte_de_controle/README.md#commander-la-carte-jlcpcb)) : c'est la pièce au plus long délai.
5. Enregistrer chaque commande dans le [registre des dépenses](../../09_finances/registre_depenses.csv) avec l'ID de nomenclature.
6. Mettre à jour les colonnes *Prix unitaire* et *Date du prix*.

La procédure complète d'achat pour une commande client est dans [08_production/02_approvisionnement.md](../../08_production/02_approvisionnement.md).

## Ouvrir les CSV dans un tableur

Les fichiers sont encodés en **UTF-8**, avec la **virgule** comme séparateur et le **point** comme séparateur décimal dans les colonnes numériques.

- **Excel** : *Données → À partir d'un fichier texte/CSV*, choisir l'encodage UTF-8 et le délimiteur virgule. (Un double-clic sur le fichier peut tout mettre dans une seule colonne si Windows est configuré en français.)
- **LibreOffice Calc** : à l'ouverture, cocher « Virgule » comme séparateur.
- **Google Sheets** : *Fichier → Importer*.

Toujours **réenregistrer en CSV** (et non en `.xlsx`) pour que GitHub affiche le tableau et que les différences entre versions restent lisibles.

## Lien avec la fabrication de la carte

`03_electrique/carte_de_controle/fabrication/bom.csv` est le fichier **généré par KiCad au format JLCPCB**. Il sert à la commande d'assemblage et ne doit pas être modifié à la main. `nomenclature_carte_controle.csv` en est une version enrichie pour l'achat et la compréhension (descriptions, références fabricant, pièces montées à la main, fiches de connecteurs). Après chaque révision de la carte, mettre les deux à jour.
