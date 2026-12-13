# Révisions de la machine

Une **révision de la machine** est une combinaison figée de tout ce qui la définit. Deux machines de la même révision sont identiques.

| Élément | Exemple |
|---|---|
| Révision de la carte de contrôle | rév. _ |
| Version du programme | 1.0.0 |
| BOM | `06_BOM/` au commit de l'étiquette |
| Structure | Fichiers de `04_mecanique/` au commit de l'étiquette |
| Documentation client | Manuel v1.0 |

## Figer une révision
1. Vérifier qu'il ne reste aucun point ouvert bloquant (🔴) et aucune ligne « À confirmer » ou « À choisir » dans la BOM.
2. Remplir le tableau ci-dessous.
3. Créer une étiquette Git annotée :
   ```bash
   git tag -a machine-v1.0 -m "Machine v1.0 : programme 1.0.0"
   git push origin machine-v1.0
   ```
4. Créer une *Release* GitHub sur cette étiquette, en y joignant un zip des fichiers de fabrication (Gerber, BOM, STL, PDF des schémas).
5. Ajouter une entrée dans le [CHANGELOG](../../CHANGELOG.md).

## Révisions publiées

| Révision | Date | Carte | Programme | Étiquette Git | Remarques |
|---|---|---|---|---|---|
| *(aucune pour l'instant)* | | | | | |
