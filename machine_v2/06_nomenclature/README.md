# V2 · 06 · Nomenclature (BOM)

## ➡️ [Ouvrir la BOM interactive (Google Sheets)](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit)

C'est la **version de travail** : liens, prix, total pour une ou plusieurs machines, et indicateurs de couleur pour les liens morts, les stocks et les prix à revoir. Voir le [mode d'emploi](google_sheets/README.md).

| Document | Rôle |
|---|---|
| [BOM interactive](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit) | Version de travail, à modifier ici |
| [`nomenclature_machine.csv`](nomenclature_machine.csv) | Copie datée du 2026-12-13, conservée dans le dépôt |
| [`google_sheets/`](google_sheets/README.md) | Script et mode d'emploi de la BOM interactive |

Si Google demande de se connecter, la feuille n'est pas encore partagée publiquement.

Elle contient les pièces choisies jusqu'ici : **la mesure et le dosage**. Les identifiants et les statuts suivent les mêmes [règles](../../machine_v1/06_nomenclature/README.md) qu'en V1. Les [fournisseurs](../../08_production/fournisseurs.csv) sont communs.

## Pièces choisies

| ID | Pièce | Lien | Ce qu'il reste à vérifier |
|---|---|---|---|
| CAP-201 | Transmetteur PHEC 5-en-1 | [Manuel](../../11_references/fiches_techniques/capteur_5_en_1/PHEC_5-en-1_manuel_V1.1.pdf) | Fournisseur et prix (PO-18) |
| CAP-202 | Électrode de pH | | Variante reçue (PO-18) |
| CAP-203 | Électrode de conductivité | | **Constante K** (PO-23, ci-dessous) |
| ELE-201 | Module RS485 | [Amazon](https://www.amazon.ca/dp/B0CTR3VWSX) | Puce et tension de 3,3 V (PO-25) |
| ACT-201 | Pompes doseuses INTLLAB | [Amazon](https://www.amazon.ca/dp/B07Q1C3PW2) | Variante, débit, courant (PO-26) |
| HYD-201 | Tubes de dosage | [Amazon](https://www.amazon.ca/dp/B0H6G4DDML) | Diamètres et matériau (PO-26) |

## Constante K de l'électrode de conductivité (PO-23)

Elle est inscrite sur l'électrode, et sur l'écran du transmetteur s'il en a un (« EC-1.0 » ou « EC-10 »). Elle fixe à la fois la plage et l'exactitude, annoncée à ±1 % de la **pleine échelle** :

| Électrode | Plage | Exactitude | Erreur à 1,5 mS/cm | Convient pour |
|:-:|---|---|:-:|---|
| K = 1 | 0 à 2,0 mS/cm | ±0,02 mS/cm | ±1,3 % | Laitue et verdures, si la CE reste sous 2 mS/cm |
| K = 10 | 0 à 20 mS/cm | ±0,20 mS/cm | ±13 % | Cultures plus exigeantes (tomate…), mais hors de la cible de ±5 % |

Aucune des deux ne couvre à la fois la plage de 0 à 5 mS/cm **et** l'exactitude de ±5 % du [cahier des charges](../01_cahier_des_charges/README.md). Pour de la laitue, **K = 1 est le meilleur choix**.

## Ajouter une pièce
- Une pièce **identique** à celle de la V1 garde son identifiant : reprendre les informations de sa ligne dans la [nomenclature de la V1](../../machine_v1/06_nomenclature/nomenclature_machine.csv).
- Une pièce **différente** prend un nouveau numéro, à partir de **201** (`CAP-204`, `ELE-202`…).
- Enregistrer l'achat dans le [registre des dépenses](../../09_finances/registre_depenses.csv), avec la destination `V2`.
