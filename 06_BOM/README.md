# 06 · BOM

## ➡️ [Ouvrir la BOM dans Google Sheets](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit)

**C'est la version de travail** : pièces, liens d'achat, prix, total pour une ou plusieurs machines, et couleurs pour les liens morts, les ruptures de stock et les prix à revoir. Voir le [mode d'emploi](google_sheets/README.md).

Si Google demande de se connecter, la feuille n'est pas encore partagée publiquement.

| Fichier | Rôle |
|---|---|
| [`bom_machine.csv`](bom_machine.csv) | Copie de la feuille, datée du 2026-12-13 |
| [`bom_carte_de_controle.csv`](bom_carte_de_controle.csv) | Composants de la [carte de contrôle](../03_electrique/carte_de_controle/README.md), avec les références LCSC |
| [`google_sheets/`](google_sheets/README.md) | Script et mode d'emploi de la feuille |
| [`fiches_techniques/`](fiches_techniques/) | Fiches des fabricants. Elles leur appartiennent : la licence MIT ne les couvre pas |
| [`glossaire.md`](glossaire.md) | Définition des termes techniques |
| [`fournisseurs.csv`](../08_production/fournisseurs.csv) | Fournisseurs habituels et délais |

## Encore absent de la feuille

La feuille contient la **mesure et le dosage**. Ces pièces sont toujours utilisées par la machine, mais n'y sont pas encore. Leurs détails sont dans la [BOM du premier prototype](../archives/premier_prototype/bom_premier_prototype.csv) :

- [ ] `ELE-001` Carte de contrôle rév. A
- [ ] `ELE-002` Module ESP32 30 broches
- [ ] `ELE-003` Bloc d'alimentation 12 V
- [ ] `ELE-004` Relais statiques (×3) : circulation et deux lumières
- [ ] `ACT-003` Pompe de circulation
- [ ] Protection du secteur, prises, câblage et structure

## À vérifier sur les pièces choisies

| ID | Pièce | Reste à vérifier |
|---|---|---|
| CAP-201 | Transmetteur PHEC 5-en-1 | Fournisseur et prix (PO-18) |
| CAP-202 | Électrode de pH | Variante reçue (PO-18) |
| CAP-203 | Électrode de conductivité | Rien : **K = 1,0**, lue sur l'étiquette |
| ELE-201 | [Module RS485](https://www.amazon.ca/dp/B0CTR3VWSX) | Rien : fonctionne en 3,3 V |
| ACT-201 | [Pompes doseuses INTLLAB](https://www.amazon.ca/dp/B07Q1C3PW2) | Variante, débit, courant (PO-26) |
| HYD-201 | [Tubes de dosage](https://www.amazon.ca/dp/B0H6G4DDML) | Diamètres et matériau (PO-26) |

## Règles

- **Identifiant** : `CAT-nnn` (`CAP`, `ELE`, `ACT`, `CAB`, `MEC`, `QUI`, `HYD`, `CON`, `OPT`). Il n'est jamais réutilisé. Une nouvelle pièce prend le prochain numéro libre à partir de 201.
- **Quantité** : pour **une** machine.
- **Achat** : l'enregistrer dans le [registre des dépenses](../09_finances/registre_depenses.csv), avec l'identifiant de la pièce.

| Statut | Signification |
|---|---|
| **Validé** | Référence confirmée, pièce en service |
| **À confirmer** | Pièce choisie, caractéristique à vérifier |
| **À choisir** | Besoin connu, pièce pas encore choisie |
| **Option** | Facultative |
| **Hors machine** | Nécessaire à l'installation, mais non fournie |
| **Retiré** | Plus utilisée, gardée pour l'historique |

`03_electrique/carte_de_controle/fabrication/bom.csv` est le fichier généré par KiCad pour JLCPCB : ne pas le modifier à la main.
